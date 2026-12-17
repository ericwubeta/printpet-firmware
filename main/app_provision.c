// main/app_provision.c —— 设备端配网(softAP + 网页表单)。
//
// 流程(全程手机,不需要电脑):
//   手机连热点 Bambu-Setup(setup123) → 网页开 192.168.4.1 →
//   1) 选 WiFi 并立即连接(APSTA,边连边保持热点)
//   2) 填拓竹账号手机号 + 短信验证码,设备端直接调用拓竹接口
//   3) 登录后选择打印机 → 写 NVS → 重启
// 高级选项里仍保留手动填 Token/序列号(老用户或接口变动时兜底)。
#include "printpet_text.h"
#include "app_provision.h"
#include "app_identity.h"

#include <stdio.h>
#include <stdlib.h>      // atoi(delwifi 的槽位下标)
#include <string.h>
#include <time.h>

#include "app_config.h"
#include "app_camera_config.h"
#include "app_wifi.h"
#include "app_wifi_station.h"
#include "bambu_ca.h"          // api.bambulab.cn 的中间 CA + 根 CA
#include "bsp_display.h"      // bsp_lvgl_lock(网页线程更新屏幕要加锁)
#include "cJSON.h"
#include "esp_event.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_system.h"       // esp_restart()
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "font_zh.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "lwip/ip4_addr.h"
#include "lwip/netdb.h"
#include "lwip/ip_addr.h"
#include "lwip/sockets.h"

#include "nvs_flash.h"

#include "app_secrets.h"

static const char *TAG = "provision";

#define PROV_SSID "Bambu-Setup"
#define PROV_PASS "setup123"          // WPA2 至少 8 位

#ifdef PRINTPET_ENGLISH
#define PROV_DEFAULT_REGION BAMBU_REGION_GLOBAL
#define PROV_DEFAULT_NAME "global"
#else
#define PROV_DEFAULT_REGION BAMBU_REGION_CHINA
#define PROV_DEFAULT_NAME "china"
#endif
#define ACCOUNT_FORM_CAP (3 * BAMBU_ACCOUNT_CAP + 64)
#define API_RSP_MAX 3072             // 短信、登录响应上限
#define BIND_RSP_MAX 8192            // 账号可能绑定多于八台，先收列表再选择
#define DISCOVERY_LIMIT 32
#define DISCOVERY_TIMEOUT_US (5LL * 60 * 1000000)
#define STRINGIFY_NUM(n) STRINGIFY_NUM_IMPL(n)
#define STRINGIFY_NUM_IMPL(n) #n
#define TIME_VALID_EPOCH 1700000000   // 2023-11-15;早于此视为未校时,证书校验会失败

// ------------------------------------------------------------ 网页

static const char *PAGE_HTML =
PP_TEXT("<!doctype html><html lang='zh-CN'><head><meta charset='utf-8'>", "<!doctype html><html lang='en'><head><meta charset='utf-8'>")
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>" APP_PRODUCT_NAME PP_TEXT(" 配网</title><style>", " Setup</title><style>")
"body{font-family:system-ui,sans-serif;background:#0b0f16;color:#e6edf3;"
"max-width:420px;margin:0 auto;padding:20px}"
"h2{color:#34d97b;font-size:20px;margin:8px 0}"
"h3{font-size:15px;margin:24px 0 4px}"
"p{color:#6b7a8c;font-size:13px;line-height:1.6}"
"label{display:block;margin:12px 0 4px;font-size:13px;color:#6b7a8c}"
"input,select{width:100%;box-sizing:border-box;padding:10px;border-radius:6px;"
"border:1px solid #1e2a38;background:#141b25;color:#e6edf3;font-size:15px}"
"button{margin-top:14px;width:100%;padding:12px;border:0;border-radius:6px;"
"background:#00c853;color:#fff;font-size:16px;cursor:pointer}"
"button.mini{width:auto;padding:7px 14px;margin:0;font-size:13px;background:#2a3546}"
"button:disabled{opacity:.5}"
"ul{list-style:none;padding:0;margin:8px 0}"
"li{display:flex;align-items:center;justify-content:space-between;gap:8px;"
"padding:10px 12px;border:1px solid #1e2a38;border-radius:6px;margin:6px 0;"
"background:#141b25;font-size:14px}"
"li.tap{cursor:pointer}"
".r{color:#6b7a8c;font-size:12px;flex-shrink:0}"
"#net{margin-top:10px;padding:10px;border-radius:6px;border:1px solid #1e2a38;"
"background:#141b25;font-size:13px;color:#6b7a8c}"
"#net.ok{color:#34d97b;border-color:#1d6b43}"
"#msg{margin-top:12px;font-size:13px;color:#6b7a8c;min-height:18px}"
"#msg.ok{color:#34d97b}#msg.err{color:#ff6b6b}"
"details{margin-top:22px;border-top:1px solid #1e2a38;padding-top:12px}"
"summary{font-size:13px;color:#6b7a8c;cursor:pointer}"
"</style></head><body>"
"<h2>" APP_PRODUCT_NAME PP_TEXT(" · 配网</h2>", " · Setup</h2>")
PP_TEXT("<p>全程手机完成，不需要电脑。</p>", "<p>Set up the Passport from your phone.</p>")
PP_TEXT("<h3>1. 连接 WiFi（设备要上网才能登录拓竹）</h3>", "<h3>1. Connect to Wi-Fi</h3>")
PP_TEXT("<button onclick='doScan()'>扫描附近 WiFi</button><div id='aps'></div>", "<button onclick='doScan()'>Scan for networks</button><div id='aps'></div>")
PP_TEXT("<label>WiFi 名称（点上方列表自动填，隐藏网络手输）</label><input id='ssid'>", "<label>Network name (select above or type it)</label><input id='ssid'>")
PP_TEXT("<label>WiFi 密码</label><input id='pass' type='password'>", "<label>Wi-Fi password</label><input id='pass' type='password'>")
PP_TEXT("<button id='joinBtn' onclick='joinWifi()'>连接这个 WiFi</button>", "<button id='joinBtn' onclick='joinWifi()'>Connect to Wi-Fi</button>")
PP_TEXT("<div id='net'>未连接，请先完成本步</div>", "<div id='net'>Not connected. Choose a network to continue.</div>")
"<div id='saved'></div>"
PP_TEXT("<h3>2. 拓竹账号</h3>", "<h3>2. Bambu Lab account</h3>")
PP_TEXT("<label for='region'>账号区域</label><select id='region' onchange='changeRegion()'>", "<label for='region'>Account region</label><select id='region' onchange='changeRegion()'>")
PP_TEXT("<option value='china'>中国区</option><option value='global'>全球区 (Global)</option></select>", "<option value='china'>Mainland China</option><option value='global'>Global</option></select>")
PP_TEXT("<label id='accountLabel' for='account'>手机号</label>", "<label id='accountLabel' for='account'>Email address</label>")
"<input id='account' maxlength='160' autocomplete='username'>"
PP_TEXT("<button id='sendBtn' onclick='sendCode()'>发送验证码</button>", "<button id='sendBtn' onclick='sendCode()'>Send code</button>")
PP_TEXT("<label>验证码</label><input id='code' inputmode='numeric' maxlength='6'>", "<label>Verification code</label><input id='code' inputmode='numeric' maxlength='6'>")
PP_TEXT("<button id='loginBtn' onclick='doLogin()'>登录并读取打印机</button>", "<button id='loginBtn' onclick='doLogin()'>Sign in and find printers</button>")
"<div id='discovered' hidden></div>"
"<details><summary>Camera (optional)</summary>"
"<p>Connect the printer and Passport to the same LAN. Configure each printer separately.</p>"
"<label>Printer</label><select id='camidx' onchange='selectCamera()'></select>"
"<label>Printer IP or hostname</label><input id='camhost' maxlength='63' placeholder='192.168.1.100'>"
"<label>LAN access code (8 characters)</label><input id='camcode' type='password' maxlength='8' autocomplete='new-password'>"
"<p id='camcodehint'>Leave blank to keep the saved code.</p>"
"<label>Model / short name (optional)</label><input id='cammodel' maxlength='24'>"
"<label>Camera source</label><select id='cammode'><option value='0'>Auto</option>"
"<option value='1'>JPEG preview</option><option value='2'>A1 / P1 camera</option></select>"
"<label><input id='campair' type='checkbox' style='width:auto'> Pair again after printer replacement / certificate change</label>"
"<button onclick='saveCamera()'>Save camera and restart</button></details>"
PP_TEXT("<details><summary>高级：手动填 Token / 序列号</summary>", "<details><summary>Advanced: enter a token and serial numbers</summary>")
PP_TEXT("<p>仅在接口异常或需要改单台配置时使用，正常流程不用管这里。</p>", "<p>Use manual setup if sign-in fails or you need to edit an individual printer.</p>")
PP_TEXT("<label for='uid'>拓竹 User ID</label><input id='uid' inputmode='numeric' maxlength='32'>", "<label for='uid'>Bambu User ID</label><input id='uid' inputmode='numeric' maxlength='32'>")
PP_TEXT("<label for='token'>拓竹 Token（accessToken）</label>", "<label for='token'>Bambu access token</label>")
"<input id='token' type='password' maxlength='" STRINGIFY_NUM(BAMBU_TOKEN_FORM_MAX) "' autocomplete='off'>"
PP_TEXT("<p>同一账号保留已保存的令牌可留空。切换区域或账号时，需要填写对应的新令牌。</p>", "<p>Leave the token blank to keep it for the same account. Enter a new token when changing the account or region.</p>")
"<div id='manualPrinters'></div>"
PP_TEXT("<button id='saveBtn' onclick='doSave()' disabled>保存并重启</button>", "<button id='saveBtn' onclick='doSave()' disabled>Save and restart</button>")
"</details>"
"<div id='msg'></div>"
"<script>"
"const $=s=>document.querySelector(s);"
"const printerLimit=" STRINGIFY_NUM(CFG_MACHINE_MAX) ";"
"const slots=Array.from({length:printerLimit},(_,i)=>i+1);"
"const fields=['uid','token',...slots.flatMap(i=>['sn'+i,'name'+i])];"
PP_TEXT("for(const i of slots){for(const [key,title,max] of [['sn','序列号',32],['name','名称（选填）',16]]){", "for(const i of slots){for(const [key,title,max] of [['sn','Serial number',32],['name','Name (optional)',16]]){")
"const input=document.createElement('input');input.id=key+i;input.maxLength=max;"
PP_TEXT("const label=document.createElement('label');label.htmlFor=input.id;label.textContent=i+'号机 '+title;", "const label=document.createElement('label');label.htmlFor=input.id;label.textContent='Printer '+i+' '+title;")
"$('#manualPrinters').append(label,input)}}"
"let netOk=false;"
"function region(){return $('#region').value}"
"function changeRegion(){const global=region()==='global';const input=$('#account');"
PP_TEXT("$('#accountLabel').textContent=global?'邮箱地址':'手机号';", "$('#accountLabel').textContent=global?'Email address':'Phone number';")
"input.type=global?'email':'tel';input.inputMode=global?'email':'tel';input.value='';"
"$('#code').value='';$('#token').value='';$('#discovered').hidden=true;$('#discovered').textContent=''}"
"function accountOK(){const a=$('#account');return region()==='global'?"
"(!!a.value.trim()&&a.checkValidity()):/^[0-9]{6,15}$/.test(a.value.trim())}"
"$('#region').value='" PROV_DEFAULT_NAME "';changeRegion();"
"function msg(t,cls){const e=$('#msg');e.textContent=t;e.className=cls||''}"
"async function jget(u){const r=await fetch(u);return r.json()}"
"async function jpost(u,b){const r=await fetch(u,{method:'POST',"
"headers:{'Content-Type':'application/x-www-form-urlencoded'},body:b});"
"return r.json()}"
"function li(text,right,cls){const e=document.createElement('li');"
"const s=document.createElement('span');s.textContent=text;e.appendChild(s);"
"if(right){const r=document.createElement('span');r.className='r';"
"r.textContent=right;e.appendChild(r)}if(cls)e.className=cls;return e}"
"function enc(s){return encodeURIComponent(s)}"
"async function pollNet(){try{const d=await jget('/netstatus');netOk=!!d.sta;"
"const n=$('#net');n.className=netOk?'ok':'';"
PP_TEXT("n.textContent=netOk?('已联网：'+d.ssid+' ('+d.ip+')'):'未连接，请先完成本步';", "n.textContent=netOk?('Online: '+d.ssid+' ('+d.ip+')'):'Not connected. Connect to Wi-Fi first.';")
"return netOk}catch(e){return false}}"
PP_TEXT("async function doScan(){msg('扫描中…');", "async function doScan(){msg('Scanning…');")
"try{const d=await jget('/scan');const c=$('#aps');c.innerHTML='';"
PP_TEXT("if(!d.aps.length){msg('没扫到 WiFi，再试一次','err');return}", "if(!d.aps.length){msg('No networks found. Try again.','err');return}")
"const ul=document.createElement('ul');"
"d.aps.forEach(a=>{const e=li(a.ssid,a.rssi+' dBm','tap');"
"e.onclick=()=>{$('#ssid').value=a.ssid;$('#pass').focus();"
PP_TEXT("msg('已选 '+a.ssid+'，输密码后点连接')};ul.appendChild(e)});", "msg('Selected '+a.ssid+'. Enter its password and tap Connect to Wi-Fi.')};ul.appendChild(e)});")
PP_TEXT("c.appendChild(ul);msg('点选要连的 WiFi')}catch(e){msg('扫描失败，重试一次','err')}}", "c.appendChild(ul);msg('Choose a Wi-Fi network.')}catch(e){msg('Scan failed. Try again.','err')}}")
"function waitNet(){return new Promise(res=>{let t=0;"
"const iv=setInterval(async()=>{t+=2;const ok=await pollNet();"
"if(ok||t>=24){clearInterval(iv);res(ok)}},2000)})}"
"async function joinWifi(){const s=$('#ssid').value.trim();"
PP_TEXT("if(!s){msg('先填或点选 WiFi 名称','err');return}", "if(!s){msg('Choose or enter a network name.','err');return}")
"const b=$('#joinBtn');b.disabled=true;"
PP_TEXT("msg('正在连接 WiFi…热点可能短暂切信道，手机掉线请重连 Bambu-Setup');", "msg('Connecting to Wi-Fi… If your phone disconnects, rejoin Bambu-Setup.');")
"try{const d=await jpost('/joinwifi','ssid='+enc(s)+'&pass='+enc($('#pass').value));"
PP_TEXT("if(!d.ok){msg(d.err||'连接失败','err');b.disabled=false;return}}", "if(!d.ok){msg(d.err||'Connection failed.','err');b.disabled=false;return}}")
PP_TEXT("catch(e){msg('热点切换导致请求中断，请重连 Bambu-Setup 后查看网络状态','err')}", "catch(e){msg('Rejoin Bambu-Setup and check the status.','err')}")
"const ok=await waitNet();b.disabled=false;"
PP_TEXT("if(ok){msg('WiFi 已连接，继续第 2 步','ok');loadSaved()}", "if(ok){msg('Online. Continue to step 2.','ok');loadSaved()}")
PP_TEXT("else msg('WiFi 还没连上，检查密码后重试','err')}", "else msg('Still offline. Check the password and try again.','err')}")
"async function sendCode(){const p=$('#account').value.trim(),r=region();"
PP_TEXT("if(!accountOK()){msg('请输入有效的手机号或邮箱','err');return}", "if(!accountOK()){msg('Enter a valid phone number or email address.','err');return}")
PP_TEXT("if(!netOk){msg('请先完成第 1 步：连接 WiFi','err');return}", "if(!netOk){msg('Connect to Wi-Fi first.','err');return}")
PP_TEXT("const b=$('#sendBtn');b.disabled=true;msg('正在向拓竹发送验证码…');", "const b=$('#sendBtn');b.disabled=true;msg('Requesting a code from Bambu Lab…');")
"try{const d=await jpost('/sendcode','region='+r+'&account='+enc(p));"
"if(r!==region()||p!==$('#account').value.trim()){b.disabled=false;return}"
PP_TEXT("if(d.ok){msg(r==='global'?'验证码已发送，请查收邮件':'验证码已发送，请查收短信','ok');$('#code').focus()}", "if(d.ok){msg(r==='global'?'Code sent. Check your email.':'Code sent. Check your SMS.','ok');$('#code').focus()}")
PP_TEXT("else msg('发送失败：'+(d.err||'未知错误'),'err')}", "else msg('Could not send the code: '+(d.err||'Unknown error'),'err')}")
PP_TEXT("catch(e){msg('发送失败，请重试','err')}b.disabled=false}", "catch(e){msg('Could not send the code. Try again.','err')}b.disabled=false}")
"async function doLogin(){const p=$('#account').value.trim(),r=region();"
"const c=$('#code').value.trim();"
PP_TEXT("if(!accountOK()){msg('请输入有效的手机号或邮箱','err');return}", "if(!accountOK()){msg('Enter a valid phone number or email address.','err');return}")
PP_TEXT("if(!/^[0-9]{6}$/.test(c)){msg('请输入 6 位验证码','err');return}", "if(!/^[0-9]{6}$/.test(c)){msg('Enter the six-digit code.','err');return}")
PP_TEXT("if(!netOk){msg('请先完成第 1 步：连接 WiFi','err');return}", "if(!netOk){msg('Connect to Wi-Fi first.','err');return}")
PP_TEXT("const b=$('#loginBtn');b.disabled=true;msg('正在登录并读取打印机，请稍候…');", "const b=$('#loginBtn');b.disabled=true;msg('Signing in and finding printers…');")
"try{const d=await jpost('/login','region='+r+'&account='+enc(p)+'&code='+enc(c));"
"if(r!==region()||p!==$('#account').value.trim()){b.disabled=false;return}"
PP_TEXT("if(d.ok&&d.devices){showDiscovered(d);msg(d.more?'已列出前 '+d.devices.length+' 台，其他设备可手动填写':'选择要监控的打印机','ok')}", "if(d.ok&&d.devices){showDiscovered(d);msg(d.more?'Showing the first '+d.devices.length+' printers. Add others manually.':'Choose the printers to monitor.','ok')}")
PP_TEXT("else if(d.ok){msg('已保存 '+d.count+' 台打印机，设备即将重启…','ok');return}", "else if(d.ok){msg('Saved '+d.count+' printers. Restarting…','ok');return}")
PP_TEXT("else msg('登录失败：'+(d.err||'未知错误'),'err')}", "else msg('Sign-in failed: '+(d.err||'Unknown error'),'err')}")
PP_TEXT("catch(e){msg('登录超时，请重试','err')}b.disabled=false}", "catch(e){msg('Sign-in timed out. Try again.','err')}b.disabled=false}")
"function showDiscovered(d){const box=$('#discovered');box.textContent='';box.hidden=false;"
"const list=document.createElement('ul');const checks=d.devices.map((p,i)=>{"
"const row=document.createElement('li'),label=document.createElement('label'),check=document.createElement('input');"
"check.type='checkbox';check.value=p.index;check.style.width='auto';check.checked=d.devices.length<=printerLimit;"
PP_TEXT("label.style.margin='0';label.append(check,document.createTextNode(' '+(p.name||('打印机 '+(i+1)))+' · '+p.serial));", "label.style.margin='0';label.append(check,document.createTextNode(' '+(p.name||('Printer '+(i+1)))+' · '+p.serial));")
"row.append(label);list.append(row);return check});"
PP_TEXT("const save=document.createElement('button');save.textContent='保存所选打印机';", "const save=document.createElement('button');save.textContent='Save selected printers';")
"save.onclick=()=>saveDiscovered(d.session,checks,save);box.append(list,save)}"
"async function saveDiscovered(session,checks,save){const chosen=checks.filter(c=>c.checked).map(c=>c.value);"
PP_TEXT("if(!chosen.length||chosen.length>printerLimit){msg('请选择 1 到 '+printerLimit+' 台打印机','err');return}", "if(!chosen.length||chosen.length>printerLimit){msg('Choose 1 to '+printerLimit+' printers.','err');return}")
"save.disabled=true;try{const d=await jpost('/discover','session='+session+'&selected='+chosen.join(','));"
PP_TEXT("if(d.ok){msg('已保存 '+d.count+' 台打印机，设备即将重启…','ok');return}", "if(d.ok){msg('Saved '+d.count+' printers. Restarting…','ok');return}")
PP_TEXT("msg(d.err||'保存失败','err')}catch(e){msg('保存失败，请重试','err')}save.disabled=false}", "msg(d.err||'Could not save.','err')}catch(e){msg('Could not save. Try again.','err')}save.disabled=false}")
"async function loadSaved(){const d=await jget('/wifis');"
"const c=$('#saved');c.innerHTML='';if(!d.wifis.length)return;"
"const ul=document.createElement('ul');"
"d.wifis.forEach(w=>{const e=li(w.ssid);"
"const b=document.createElement('button');"
PP_TEXT("b.className='mini';b.textContent='删除';", "b.className='mini';b.textContent='Remove';")
"b.onclick=async()=>{await jpost('/delwifi','idx='+w.i);loadSaved();"
PP_TEXT("msg('已删除 '+w.ssid+'，重启后不再连接')};", "msg('Removed '+w.ssid+'. It will not reconnect after restart.')};")
"e.appendChild(b);ul.appendChild(e)});"
"c.appendChild(ul)}"
"async function loadCfg(){try{const d=await jget('/cfg');if(d.err)throw Error(d.err);"
"if(d.region&&d.region!==region()){$('#region').value=d.region;changeRegion()}"
"fields.forEach(k=>{$('#'+k).value=d[k]||''});$('#saveBtn').disabled=false}"
PP_TEXT("catch(e){msg('读取已保存配置失败，请刷新重试','err')}}", "catch(e){msg('Could not read saved settings. Refresh and try again.','err')}}")
"async function doSave(){const bytes=new TextEncoder();"
"const longName=slots.find(i=>bytes.encode($('#name'+i).value).length>16);"
PP_TEXT("if(longName){msg(longName+'号机名称过长，请缩短到 16 个 UTF-8 字节以内','err');return}", "if(longName){msg('Printer '+longName+': shorten the name to 16 UTF-8 bytes.','err');return}")
"const b='region='+region()+'&'+fields.map(k=>k+'='+enc($('#'+k).value)).join('&');"
"const button=$('#saveBtn');button.disabled=true;try{const d=await jpost('/save',b);"
PP_TEXT("msg(d.ok?'已保存，设备即将重启…':(d.err||'保存失败'),d.ok?'ok':'err');if(d.ok)return}", "msg(d.ok?'Saved. Restarting…':(d.err||'Could not save.'),d.ok?'ok':'err');if(d.ok)return}")
PP_TEXT("catch(e){msg('保存失败，请重试','err')}button.disabled=false}", "catch(e){msg('Could not save. Try again.','err')}button.disabled=false}")
"let cameras=[];async function loadCameras(){try{const d=await jget('/camera');cameras=d.machines||[];"
"const sel=$('#camidx');sel.textContent='';cameras.forEach(c=>{const o=document.createElement('option');"
"o.value=c.index;o.textContent=c.name||('Printer '+(c.index+1));sel.appendChild(o)});selectCamera()}catch(e){}}"
"function selectCamera(){const c=cameras.find(c=>c.index===Number($('#camidx').value));if(!c)return;"
"$('#camhost').value=c.host||'';$('#cammodel').value=c.model||'';$('#cammode').value=String(c.mode||0);"
"$('#camcode').value='';$('#campair').checked=false;$('#camcodehint').textContent=c.has_code?"
"'Code saved. Leave blank to keep it.':'Enter the LAN access code shown on the printer.'}"
"async function saveCamera(){const b='idx='+enc($('#camidx').value)+'&host='+enc($('#camhost').value.trim())"
"+'&code='+enc($('#camcode').value)+'&model='+enc($('#cammodel').value)+'&mode='+enc($('#cammode').value)"
"+'&pair='+($('#campair').checked?'1':'0');try{const d=await jpost('/camera',b);"
"msg(d.ok?'Camera saved. Restarting...':(d.err||'Camera save failed'),d.ok?'ok':'err')}"
"catch(e){msg('Camera save failed','err')}}"
"pollNet();setInterval(pollNet,3000);loadSaved();loadCfg();loadCameras();"
"</script></body></html>";

static const char *SAVED_HTML =
PP_TEXT("<!doctype html><html lang='zh-CN'><head><meta charset='utf-8'>", "<!doctype html><html lang='en'><head><meta charset='utf-8'>")
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"</head><body style='font-family:system-ui;background:#0b0f16;color:#e6edf3;"
"text-align:center;padding-top:60px'>"
PP_TEXT("<h2 style='color:#34d97b'>已保存</h2>", "<h2 style='color:#34d97b'>Saved</h2>")
PP_TEXT("<p style='color:#6b7a8c'>设备 3 秒后自动重启并开始监控。</p></body></html>", "<p style='color:#6b7a8c'>The Passport will restart and begin monitoring in 3 seconds.</p></body></html>");

// ------------------------------------------------------------ 表单解析
// 所有 HTTP handler 顺序执行(httpd 单任务),共享一个静态缓冲省 RAM。
// 注意:handler 里用 SBUF 作长度,不能用 sizeof(指针)。
#define SBUF 1400
static char s_buf[SBUF];

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// urldecode,遇到 & 或串尾停止
static bool url_decode(const char *in, char *out, size_t cap)
{
    size_t used = 0;
    for (const char *p = in; *p && *p != '&'; p++) {
        unsigned char c = (unsigned char)*p;
        if (*p == '+') {
            c = ' ';
        } else if (*p == '%') {
            if (!p[1] || !p[2] || hexval(p[1]) < 0 || hexval(p[2]) < 0) return false;
            c = (unsigned char)(hexval(p[1]) * 16 + hexval(p[2]));
            p += 2;
        }
        if (!c || used + 1 >= cap) return false;
        out[used++] = (char)c;
    }
    out[used] = 0;
    return true;
}

// 从 urlencoded body 里取字段(%XX 与 + 已解码)
static bool form_field(const char *body, const char *key, char *out, size_t cap)
{
    out[0] = 0;
    size_t length = strlen(key);
    for (const char *field = body; field; ) {
        if (!strncmp(field, key, length) && field[length] == '=') {
            if (url_decode(field + length + 1, out, cap)) return true;
            out[0] = 0;
            return false;
        }
        field = strchr(field, '&');
        if (field) field++;
    }
    return true;
}

// 读 POST body 到 buf,返回长度(-1 失败)。buf 由调用方提供(静态)。
static int read_body(httpd_req_t *req, char *buf, int cap)
{
    if ((size_t)req->content_len >= (size_t)cap) return -1;
    int total = (int)req->content_len;
    int got = 0;
    while (got < total) {
        int r = httpd_req_recv(req, buf + got, total - got);
        if (r <= 0) return -1;
        got += r;
    }
    if (memchr(buf, '\0', (size_t)got)) return -1;
    buf[got] = 0;
    return got;
}

static void send_json(httpd_req_t *req, const char *json)
{
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_send(req, json, strlen(json));
}

// JSON 字符串转义(SSID 可能含引号/反斜杠),返回写入 out 的长度
static int json_str(const char *in, char *out, int cap)
{
    int o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p; p++) {
        if (*p < 0x20) {
            if (o + 6 >= cap) break;
            snprintf(out + o, 7, "\\u%04x", (unsigned)*p);
            o += 6;
            continue;
        }
        if (*p == '"' || *p == '\\') {
            if (o + 2 >= cap) break;
            out[o++] = '\\';
        }
        if (o + 1 >= cap) break;
        out[o++] = (char)*p;
    }
    out[o] = 0;
    return o;
}

static esp_err_t json_start_chunks(httpd_req_t *req, const char *prefix)
{
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send_chunk(req, prefix, strlen(prefix));
}

static esp_err_t json_finish_chunks(httpd_req_t *req, const char *suffix)
{
    esp_err_t result = httpd_resp_send_chunk(req, suffix, strlen(suffix));
    return result == ESP_OK ? httpd_resp_send_chunk(req, NULL, 0) : result;
}

static esp_err_t json_config_field(httpd_req_t *req, const char *key, const char *value, char *scratch, int cap)
{
    char prefix[20];
    int length = snprintf(prefix, sizeof(prefix), ",\"%s\":\"", key);
    esp_err_t result = httpd_resp_send_chunk(req, prefix, length);
    if (result != ESP_OK) return result;
    int used = json_str(value, scratch, cap);
    if (used) {
        result = httpd_resp_send_chunk(req, scratch, used);
        if (result != ESP_OK) return result;
    }
    return httpd_resp_send_chunk(req, "\"", 1);
}

// ------------------------------------------------------------ 联网 / 拓竹 API

// 按 UTF-8 边界截断复制(打印机名可能是中文,不能从半个汉字切开)
static void utf8_copy(char *dst, int cap, const char *src)
{
    if (!src) src = "";
    int n = (int)strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--;
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}

static bool is_digits(const char *s, int min, int max)
{
    int n = (int)strlen(s);
    if (n < min || n > max) return false;
    for (const char *p = s; *p; p++)
        if (*p < '0' || *p > '9') return false;
    return true;
}

static bool printer_serial_valid(const char *serial, size_t cap)
{
    if (!serial || !serial[0] || strlen(serial) >= cap) return false;
    for (const char *p = serial; *p; p++) {
        if (!((*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= 'a' && *p <= 'z') || *p == '-' || *p == '_')) return false;
    }
    return true;
}

// STA 是否已拿到 IP;ip 可为 NULL
static bool sta_ip(char *ip, int n)
{
    esp_netif_t *nf = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info;
    if (!nf || esp_netif_get_ip_info(nf, &info) != ESP_OK || info.ip.addr == 0) {
        if (ip && n > 0) snprintf(ip, n, "0.0.0.0");
        return false;
    }
    if (ip && n > 0) snprintf(ip, n, IPSTR, IP2STR(&info.ip));
    return true;
}

// TLS 证书校验依赖系统时间;首次配网没有 app_wifi 启动的 SNTP,这里补一次。
static bool wait_time_sync(uint32_t ms)
{
    if (time(NULL) > TIME_VALID_EPOCH) return true;

    static bool s_sntp;
    if (!s_sntp) {
        esp_sntp_config_t c = ESP_NETIF_SNTP_DEFAULT_CONFIG("ntp1.aliyun.com");
        // app_wifi 路径可能已启动过 SNTP,重复 init 会返回 INVALID_STATE,忽略即可
        esp_netif_sntp_init(&c);
        s_sntp = true;
        ESP_LOGI(TAG, PP_TEXT("SNTP 启动(配网校时)", "Starting time sync for setup"));
    }

    TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(ms);
    while (time(NULL) <= TIME_VALID_EPOCH) {
        if (xTaskGetTickCount() > end) return false;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGI(TAG, PP_TEXT("校时完成,当前 time=%ld", "Clock synchronized: time=%ld"), (long)time(NULL));
    return true;
}

static bool ensure_online(bambu_region_t region, char *err, int n)
{
    char ip[20];
    if (!sta_ip(ip, sizeof(ip))) {
        snprintf(err, n, PP_TEXT("请先完成第 1 步：连接 WiFi", "Connect to Wi-Fi first."));
        return false;
    }
    if (!wait_time_sync(10000)) {
        snprintf(err, n, PP_TEXT("WiFi 已连但校时失败，请确认该 WiFi 能正常上网", "Wi-Fi connected, but time sync failed. Check internet access."));
        return false;
    }
    ESP_LOGI(TAG, PP_TEXT("联网就绪 ip=%s time=%ld heap=%u", "Internet ready: IP=%s time=%ld heap=%u"), ip, (long)time(NULL),
             (unsigned)esp_get_free_heap_size());

    // DNS 诊断:解析失败时 TLS 连接会一直等到超时
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM };
    struct addrinfo *res = NULL;
    int64_t t0 = esp_timer_get_time();
    int gr = getaddrinfo(bambu_cloud_for_region(region)->api_host, "443", &hints, &res);
    if (gr == 0 && res) {
        struct sockaddr_in *sa = (struct sockaddr_in *)res->ai_addr;
        ESP_LOGD(TAG, PP_TEXT("DNS 解析成功 %s:%u, 耗时 %lld ms", "DNS resolved %s:%u in %lld ms"),
                 inet_ntoa(sa->sin_addr), (unsigned)ntohs(sa->sin_port),
                 (long long)((esp_timer_get_time() - t0) / 1000));
        freeaddrinfo(res);
    } else {
        ESP_LOGE(TAG, PP_TEXT("DNS 解析失败: %d, 耗时 %lld ms", "DNS failed: %d in %lld ms"), gr,
                 (long long)((esp_timer_get_time() - t0) / 1000));
    }
    return true;
}

typedef struct {
    char *buf;
    int cap;
    int len;
} http_rsp_t;

static esp_err_t http_evt(esp_http_client_event_t *e)
{
    http_rsp_t *r = (http_rsp_t *)e->user_data;
    if (e->event_id == HTTP_EVENT_ON_DATA && r && r->buf && e->data_len > 0) {
        int n = e->data_len;
        if (r->len + n > r->cap - 1) n = r->cap - 1 - r->len;
        if (n > 0) {
            memcpy(r->buf + r->len, e->data, n);
            r->len += n;
            r->buf[r->len] = 0;
        }
    }
    return ESP_OK;
}

// 调用拓竹接口;body 非空=POST,空=GET。返回 HTTP 状态码,失败 -1。
static int http_call(bambu_region_t region, const char *path, const char *body, const char *token,
                     char *rsp, int cap)
{
    char url[96];
    const bambu_cloud_region_config_t *cloud = bambu_cloud_for_region(region);
    if (!cloud) return -1;
    int len = snprintf(url, sizeof(url), "%s%s", cloud->api_base, path);
    if (len < 0 || len >= (int)sizeof(url)) return -1;
    if (rsp && cap > 0) rsp[0] = 0;
    http_rsp_t r = { rsp, cap, 0 };

    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 15000,
        .buffer_size = 512,
        .buffer_size_tx = 512,
        .cert_pem = region == BAMBU_REGION_CHINA ? BAMBU_CA_PEM : NULL,
        .crt_bundle_attach = region == BAMBU_REGION_GLOBAL ? esp_crt_bundle_attach : NULL,
        .disable_auto_redirect = true,
        .event_handler = http_evt,
        .user_data = &r,
    };
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    if (!h) return -1;

    if (body) {
        esp_http_client_set_method(h, HTTP_METHOD_POST);
        esp_http_client_set_header(h, "Content-Type", "application/json");
        esp_http_client_set_post_field(h, body, (int)strlen(body));
    } else {
        esp_http_client_set_method(h, HTTP_METHOD_GET);
    }
    if (token && token[0]) {
        char auth[BAMBU_TOKEN_CAP + sizeof("Bearer ")];
        snprintf(auth, sizeof(auth), "Bearer %s", token);
        esp_http_client_set_header(h, "Authorization", auth);
    }

    int64_t t0 = esp_timer_get_time();
    ESP_LOGD(TAG, PP_TEXT("TLS 前: free=%u largest=%u min=%u", "Before TLS: free=%u largest=%u min=%u"),
             (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT),
             (unsigned)esp_get_minimum_free_heap_size());
    esp_err_t e = esp_http_client_perform(h);
    int status = (e == ESP_OK) ? esp_http_client_get_status_code(h) : -1;
    ESP_LOGI(TAG, PP_TEXT("%s -> HTTP %d, 耗时 %lld ms", "%s -> HTTP %d in %lld ms"), path, status,
             (long long)((esp_timer_get_time() - t0) / 1000));
    if (e != ESP_OK) ESP_LOGE(TAG, PP_TEXT("HTTP %s 失败: %s", "HTTP %s failed: %s"), path, esp_err_to_name(e));
    esp_http_client_cleanup(h);
    return status;
}

static const char *json_gets(cJSON *o, const char *key)
{
    if (!o) return NULL;
    cJSON *i = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(i) ? i->valuestring : NULL;
}

// 取字符串或数字标量(uid 有时是数字)
static bool json_scalar(cJSON *o, const char *key, char *out, int n)
{
    if (!o) return false;
    cJSON *i = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsString(i) && i->valuestring && i->valuestring[0]) {
        strlcpy(out, i->valuestring, n);
        return true;
    }
    if (cJSON_IsNumber(i)) {
        snprintf(out, n, "%.0f", i->valuedouble);
        return out[0] != 0;
    }
    return false;
}

// 从原始 JSON 前缀里直接抠 "uid" 数字(不建树,避免 preferences 大响应吃堆)
static bool uid_from_raw(const char *s, char *out, int n)
{
    const char *p = s ? strstr(s, "\"uid\"") : NULL;
    if (!p) return false;
    p += 5;
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    int o = 0;
    if (*p == '"') {
        p++;
        while (*p && *p != '"' && o < n - 1) out[o++] = *p++;
    } else {
        while (*p >= '0' && *p <= '9' && o < n - 1) out[o++] = *p++;
    }
    out[o] = 0;
    return o > 0;
}

// 从 API 错误响应里提取可读信息
static void cloud_error(httpd_req_t *req, int status, bool login)
{
    if (status == 429) send_json(req, PP_TEXT("{\"err\":\"请求太频繁，请稍后再试\"}", "{\"err\":\"Too many requests. Try again later.\"}"));
    else if (status < 0) send_json(req, PP_TEXT("{\"err\":\"无法连接拓竹云，请检查网络\"}", "{\"err\":\"Could not reach Bambu Cloud. Check Wi-Fi.\"}"));
    else if (login) send_json(req, PP_TEXT("{\"err\":\"登录失败，请核对账号区域和验证码\"}", "{\"err\":\"Sign-in failed. Check the account region and code.\"}"));
    else send_json(req, PP_TEXT("{\"err\":\"发送验证码失败，请核对账号区域和账号\"}", "{\"err\":\"Could not send the code. Check your account and region.\"}"));
}

// 保存一组 WiFi,返回槽位;-2 已存满,-1 写入失败
static int wifi_store(const char *ssid, const char *pass)
{
    device_config_t cfg;
    config_load(&cfg);
    int slot = -1;
    for (int i = 0; i < CFG_WIFI_MAX; i++) {
        if (cfg.wifi_ssid[i][0] && strcmp(cfg.wifi_ssid[i], ssid) == 0) { slot = i; break; }
        if (slot < 0 && !cfg.wifi_ssid[i][0]) slot = i;
    }
    if (slot < 0) return -2;
    strlcpy(cfg.wifi_ssid[slot], ssid, sizeof(cfg.wifi_ssid[slot]));
    strlcpy(cfg.wifi_pass[slot], pass, sizeof(cfg.wifi_pass[slot]));
    return config_save_wifi(&cfg) ? slot : -1;
}

// ------------------------------------------------------------ HTTP handler

static lv_obj_t *s_scr;       // 配网指引屏
static lv_obj_t *s_status;    // 底部状态行(网页保存后更新)

static void restart_cb(void *arg) { esp_restart(); }

static void schedule_restart(uint32_t ms)
{
    static bool s_armed;
    if (s_armed) return;
    s_armed = true;
    const esp_timer_create_args_t t = { .name = "prov_restart", .callback = restart_cb };
    esp_timer_handle_t h;
    esp_timer_create(&t, &h);
    esp_timer_start_once(h, (uint64_t)ms * 1000);
}

static esp_err_t root_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    // 设备端页面常改,禁止浏览器缓存,避免手机一直拿到旧版表单/脚本
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, PAGE_HTML, strlen(PAGE_HTML));
}

// 扫描附近 WiFi → JSON {aps:[{ssid,rssi}...]};APSTA 模式下 STA 扫描不影响热点。
static esp_err_t scan_handler(httpd_req_t *req)
{
    char *out = s_buf;
    wifi_scan_config_t sc = { 0 };
    esp_err_t e = esp_wifi_scan_start(&sc, true);
    if (e != ESP_OK) {
        snprintf(out, SBUF, "{\"err\":\"scan failed %d\"}", (int)e);
        send_json(req, out);
        return ESP_OK;
    }
    uint16_t n = 20;
    wifi_ap_record_t ap[20];
    if (esp_wifi_scan_get_ap_records(&n, ap) != ESP_OK) n = 0;

    int len = snprintf(out, SBUF, "{\"aps\":[");
    for (int i = 0; i < n && len < SBUF - 64; i++) {
        if (!ap[i].ssid[0]) continue;                 // 跳过隐藏网络
        if (strcmp((char *)ap[i].ssid, PROV_SSID) == 0) continue;  // 不列自己
        char esc[66];
        json_str((char *)ap[i].ssid, esc, sizeof(esc));
        len += snprintf(out + len, SBUF - len, "%s{\"ssid\":\"%s\",\"rssi\":%d}",
                        (len > 8) ? "," : "", esc, (int)ap[i].rssi);
    }
    snprintf(out + len, SBUF - len, "]}");
    send_json(req, out);
    return ESP_OK;
}

// 已存 WiFi 列表 → JSON {wifis:[{i,ssid}...]}
static esp_err_t wifis_handler(httpd_req_t *req)
{
    char *out = s_buf;
    device_config_t cfg;
    config_load(&cfg);
    int len = snprintf(out, SBUF, "{\"wifis\":[");
    for (int i = 0; i < CFG_WIFI_MAX; i++) {
        if (!cfg.wifi_ssid[i][0]) continue;
        char esc[66];
        json_str(cfg.wifi_ssid[i], esc, sizeof(esc));
        len += snprintf(out + len, SBUF - len, "%s{\"i\":%d,\"ssid\":\"%s\"}",
                        (len > 10) ? "," : "", i, esc);
    }
    snprintf(out + len, SBUF - len, "]}");
    send_json(req, out);
    return ESP_OK;
}

// 当前账号配置回填表单 → JSON(空字段表示未配置)
static esp_err_t cfg_handler(httpd_req_t *req)
{
    device_config_t cfg;
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (!config_load(&cfg)) {
        send_json(req, PP_TEXT("{\"err\":\"读取已保存配置失败\"}", "{\"err\":\"Could not read saved settings.\"}"));
        return ESP_OK;
    }
    // One escaped field at a time. Control bytes can expand to six JSON bytes.
    char escaped[(sizeof(cfg.bambu_uid) - 1) * 6 + 1];
    esp_err_t result = json_start_chunks(req, "{\"limit\":" STRINGIFY_NUM(CFG_MACHINE_MAX));
    if (result == ESP_OK) result = json_config_field(req, "uid", cfg.bambu_uid, escaped, sizeof(escaped));
    bambu_region_t selected = bambu_region_effective(cfg.bambu_region,
                                   cfg.bambu_uid[0] || cfg.bambu_token[0], PROV_DEFAULT_REGION);
    if (result == ESP_OK) result = json_config_field(req, "region",
                              bambu_cloud_for_region(selected)->name, escaped, sizeof(escaped));
    for (int i = 0; i < CFG_MACHINE_MAX; i++) {
        if (result != ESP_OK) return result;
        char key[8];
        snprintf(key, sizeof(key), "sn%d", i + 1);
        result = json_config_field(req, key, cfg.bambu_sn[i], escaped, sizeof(escaped));
        if (result != ESP_OK) return result;
        snprintf(key, sizeof(key), "name%d", i + 1);
        result = json_config_field(req, key, cfg.bambu_name[i], escaped, sizeof(escaped));
    }
    return result == ESP_OK ? json_finish_chunks(req, "}") : result;
}

// 只保存一组 WiFi(不立即连接)
static esp_err_t addwifi_handler(httpd_req_t *req)
{
    static char buf[320];
    static char out[128];
    if (read_body(req, buf, sizeof(buf)) < 0) return ESP_FAIL;
    char ssid[33], pass[65];
    if (!form_field(buf, "ssid", ssid, sizeof(ssid)) || !form_field(buf, "pass", pass, sizeof(pass)) || !ssid[0]) {
        send_json(req, PP_TEXT("{\"err\":\"ssid 为空\"}", "{\"err\":\"Enter a network name.\"}"));
        return ESP_OK;
    }
    int slot = wifi_store(ssid, pass);
    if (slot == -2) {
        send_json(req, PP_TEXT("{\"err\":\"已存满 3 组,请先删一组\"}", "{\"err\":\"Only three networks can be saved. Remove one first.\"}"));
        return ESP_OK;
    }
    ESP_LOGI(TAG, PP_TEXT("WiFi 写入 %s: 槽%d %s", "Wi-Fi save %s: slot %d %s"), slot >= 0 ? PP_TEXT("成功", "succeeded") : PP_TEXT("失败", "failed"), slot, ssid);
    snprintf(out, sizeof(out), "{\"ok\":%d}", slot >= 0 ? 1 : 0);
    send_json(req, out);
    return ESP_OK;
}

// 保存并立即连接一组 WiFi(AP 热点保持,手机可继续访问网页)
static esp_err_t joinwifi_handler(httpd_req_t *req)
{
    static char buf[320];
    if (read_body(req, buf, sizeof(buf)) < 0) return ESP_FAIL;
    char ssid[33], pass[65];
    if (!form_field(buf, "ssid", ssid, sizeof(ssid)) || !form_field(buf, "pass", pass, sizeof(pass)) || !ssid[0]) {
        send_json(req, PP_TEXT("{\"err\":\"先填或点选 WiFi 名称\"}", "{\"err\":\"Choose or enter a network name.\"}"));
        return ESP_OK;
    }

    int slot = wifi_store(ssid, pass);
    if (slot == -2) {
        send_json(req, PP_TEXT("{\"err\":\"已存满 3 组，请先在下方删一组\"}", "{\"err\":\"You already have three networks. Remove one below.\"}"));
        return ESP_OK;
    }
    if (slot < 0) {
        send_json(req, PP_TEXT("{\"err\":\"NVS 写入失败，请重试\"}", "{\"err\":\"Could not save settings. Try again.\"}"));
        return ESP_OK;
    }

    // 已联网时切网会触发 app_wifi 的自动重连;暂停它,避免把刚设的新网络顶掉
    app_wifi_pause_reconnect(20000);

    wifi_config_t wc;
    app_wifi_station_config(&wc, ssid, pass);
    esp_wifi_disconnect();                       // 未连接时返回错误,忽略
    esp_err_t e1 = esp_wifi_set_config(WIFI_IF_STA, &wc);
    esp_err_t e2 = esp_wifi_connect();
    ESP_LOGI(TAG, PP_TEXT("WiFi 立即连接 %s: set=%s connect=%s", "Wi-Fi join %s: set=%s connect=%s"),
             ssid, esp_err_to_name(e1), esp_err_to_name(e2));
    if (e1 != ESP_OK) {
        send_json(req, PP_TEXT("{\"err\":\"WiFi 参数设置失败\"}", "{\"err\":\"Could not set Wi-Fi details.\"}"));
        return ESP_OK;
    }
    send_json(req, "{\"ok\":1}");
    return ESP_OK;
}

// 当前 STA 联网状态 → JSON {sta,ip,ssid,rssi}
static esp_err_t netstatus_handler(httpd_req_t *req)
{
    char ip[20];
    bool up = sta_ip(ip, sizeof(ip));
    char ssid[66] = "";
    int rssi = 0;
    wifi_ap_record_t ap;
    if (up && esp_wifi_sta_get_ap_info(&ap) == ESP_OK && ap.ssid[0]) {
        json_str((char *)ap.ssid, ssid, sizeof(ssid));
        rssi = ap.rssi;
    }
    snprintf(s_buf, SBUF, "{\"sta\":%d,\"ip\":\"%s\",\"ssid\":\"%s\",\"rssi\":%d}",
             up ? 1 : 0, ip, ssid, rssi);
    send_json(req, s_buf);
    return ESP_OK;
}

// 连通性自检:不登录、不发短信,只验证当前账号区域的 HTTPS 通路
static esp_err_t nettest_handler(httpd_req_t *req)
{
    device_config_t cfg;
    config_load(&cfg);
    bambu_region_t region = bambu_region_effective(cfg.bambu_region,
                               cfg.bambu_uid[0] || cfg.bambu_token[0], PROV_DEFAULT_REGION);
    char err[96], ip[20];
    if (!ensure_online(region, err, sizeof(err))) {
        snprintf(s_buf, SBUF, "{\"err\":\"%s\"}", err);
        send_json(req, s_buf);
        return ESP_OK;
    }
    sta_ip(ip, sizeof(ip));
    int64_t t0 = esp_timer_get_time();
    int status = http_call(region, "", NULL, NULL, NULL, 0);
    snprintf(s_buf, SBUF,
             "{\"ip\":\"%s\",\"time\":%ld,\"heap\":%u,\"status\":%d,\"ms\":%lld}",
             ip, (long)time(NULL), (unsigned)esp_get_free_heap_size(), status,
             (long long)((esp_timer_get_time() - t0) / 1000));
    send_json(req, s_buf);
    return ESP_OK;
}

// 发送拓竹短信验证码
static esp_err_t sendcode_handler(httpd_req_t *req)
{
    static char buf[ACCOUNT_FORM_CAP];
    if (read_body(req, buf, sizeof(buf)) < 0) return ESP_FAIL;
    char account[BAMBU_ACCOUNT_CAP], region_name[8];
    if (!form_field(buf, "region", region_name, sizeof(region_name)) ||
        !form_field(buf, "account", account, sizeof(account))) {
        send_json(req, PP_TEXT("{\"err\":\"账号字段过长\"}", "{\"err\":\"The account is too long.\"}"));
        return ESP_OK;
    }
    bambu_region_t region = bambu_region_parse(region_name);
    if (!bambu_cloud_account_valid(region, account)) {
        send_json(req, PP_TEXT("{\"err\":\"请选择账号区域并填写有效的手机号或邮箱\"}", "{\"err\":\"Choose your account region and enter a valid email address or phone number.\"}"));
        return ESP_OK;
    }

    char err[96];
    if (!ensure_online(region, err, sizeof(err))) {
        snprintf(s_buf, SBUF, "{\"err\":\"%s\"}", err);
        send_json(req, s_buf);
        return ESP_OK;
    }

    char *rsp = malloc(API_RSP_MAX);
    if (!rsp) {
        send_json(req, PP_TEXT("{\"err\":\"内存不足，请重启设备\"}", "{\"err\":\"Memory is low. Restart the Passport.\"}"));
        return ESP_OK;
    }
    int status = bambu_cloud_send_code(http_call, region, account, rsp, API_RSP_MAX);
    ESP_LOGI(TAG, "Verification code request HTTP %d", status);
    if (status == 200) {
        send_json(req, "{\"ok\":1}");
    } else {
        cloud_error(req, status, false);
    }
    free(rsp);
    return ESP_OK;
}

typedef struct {
    char serial[sizeof(((device_config_t *)0)->bambu_sn[0])];
    char name[sizeof(((device_config_t *)0)->bambu_name[0])];
} cloud_printer_t;

typedef struct {
    char uid[sizeof(((device_config_t *)0)->bambu_uid)];
    char token[sizeof(((device_config_t *)0)->bambu_token)];
    bambu_region_t region;
    unsigned session;
    int64_t expires;
    int count;
    bool more;
    cloud_printer_t devices[];
} printer_discovery_t;

// HTTP requests are serialized by the web server. The previous draft expires
// and never writes account credentials until a valid roster is committed.
static printer_discovery_t *s_pending_discovery;
static unsigned s_discovery_session;

static void clear_discovery(void)
{
    free(s_pending_discovery);
    s_pending_discovery = NULL;
}

static void collect_cloud_printers(printer_discovery_t *draft, cJSON *devices, int capacity)
{
    cJSON *device = NULL;
    cJSON_ArrayForEach(device, devices) {
        const char *serial = json_gets(device, "dev_id");
        if (!printer_serial_valid(serial, sizeof(draft->devices[0].serial))) continue;
        bool duplicate = false;
        for (int i = 0; i < draft->count; i++) {
            if (!strcmp(draft->devices[i].serial, serial)) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) continue;
        if (draft->count >= capacity) {
            draft->more = true;
            break;
        }
        cloud_printer_t *row = &draft->devices[draft->count++];
        strlcpy(row->serial, serial, sizeof(row->serial));
        const char *name = json_gets(device, "name");
        if (!name) name = json_gets(device, "dev_name");
        utf8_copy(row->name, sizeof(row->name), name);
    }
}

static bool save_cloud_printers(httpd_req_t *req, const printer_discovery_t *draft,
                                const int *selection, int count)
{
    device_config_t cfg;
    if (!config_load(&cfg)) {
        send_json(req, PP_TEXT("{\"err\":\"读取原配置失败，请重试\"}", "{\"err\":\"Could not read saved settings. Try again.\"}"));
        return false;
    }
    if (!config_wifi_count(&cfg)) {
        send_json(req, PP_TEXT("{\"err\":\"请先完成第 1 步：连接 WiFi\"}", "{\"err\":\"Connect to Wi-Fi first.\"}"));
        return false;
    }
    cfg.bambu_region = draft->region;
    strlcpy(cfg.bambu_uid, draft->uid, sizeof(cfg.bambu_uid));
    strlcpy(cfg.bambu_token, draft->token, sizeof(cfg.bambu_token));
    memset(cfg.bambu_sn, 0, sizeof(cfg.bambu_sn));
    memset(cfg.bambu_name, 0, sizeof(cfg.bambu_name));
    for (int i = 0; i < count; i++) {
        const cloud_printer_t *device = &draft->devices[selection ? selection[i] : i];
        strlcpy(cfg.bambu_sn[i], device->serial, sizeof(cfg.bambu_sn[i]));
        strlcpy(cfg.bambu_name[i], device->name, sizeof(cfg.bambu_name[i]));
    }
    if (!config_save_account(&cfg)) {
        send_json(req, PP_TEXT("{\"err\":\"NVS 写入失败，请重试\"}", "{\"err\":\"Could not save settings. Try again.\"}"));
        return false;
    }
    config_mark_provisioned();
    ESP_LOGI(TAG, "Bambu account saved: region=%s, printers=%d", bambu_cloud_for_region(draft->region)->name, count);
    char response[40];
    snprintf(response, sizeof(response), "{\"ok\":1,\"count\":%d}", count);
    send_json(req, response);
    if (s_status && bsp_lvgl_lock(500)) {
        lv_label_set_text(s_status, PP_TEXT("已登录，即将重启...", "Signed in. Restarting…"));
        lv_obj_set_style_text_color(s_status, lv_color_hex(0x34D97B), 0);
        bsp_lvgl_unlock();
    }
    schedule_restart(5000);
    return true;
}

static esp_err_t send_discovery(httpd_req_t *req, const printer_discovery_t *draft)
{
    char prefix[72];
    snprintf(prefix, sizeof(prefix), "{\"ok\":1,\"session\":%u,\"more\":%s,\"devices\":[",
             draft->session, draft->more ? "true" : "false");
    esp_err_t result = json_start_chunks(req, prefix);
    if (result != ESP_OK) return result;
    for (int i = 0; i < draft->count; i++) {
        char name[(sizeof(draft->devices[0].name) - 1) * 6 + 1];
        char row[sizeof(name) + sizeof(draft->devices[0].serial) + 64];
        json_str(draft->devices[i].name, name, sizeof(name));
        int length = snprintf(row, sizeof(row), "%s{\"index\":%d,\"serial\":\"%s\",\"name\":\"%s\"}",
                              i ? "," : "", i, draft->devices[i].serial, name);
        if (length < 0 || (size_t)length >= sizeof(row)) return ESP_FAIL;
        result = httpd_resp_send_chunk(req, row, length);
        if (result != ESP_OK) return result;
    }
    return json_finish_chunks(req, "]}");
}

static int parse_cloud_selection(const char *text, int available, int indices[CFG_MACHINE_MAX])
{
    int count = 0;
    for (const char *p = text; *p;) {
        if (*p < '0' || *p > '9' || count >= CFG_MACHINE_MAX) return 0;
        char *end;
        unsigned long index = strtoul(p, &end, 10);
        if (index >= (unsigned)available || (*end && (*end != ',' || !end[1]))) return 0;
        for (int i = 0; i < count; i++) if (indices[i] == (int)index) return 0;
        indices[count++] = (int)index;
        p = *end ? end + 1 : end;
    }
    return count;
}

static esp_err_t discover_handler(httpd_req_t *req)
{
    char body[128], session[12], selected[CFG_MACHINE_MAX * 3];
    if (read_body(req, body, sizeof(body)) < 0) return ESP_FAIL;
    if (s_pending_discovery && esp_timer_get_time() >= s_pending_discovery->expires) clear_discovery();
    char expected[12];
    snprintf(expected, sizeof(expected), "%u", s_pending_discovery ? s_pending_discovery->session : 0);
    if (!s_pending_discovery || !form_field(body, "session", session, sizeof(session)) || strcmp(session, expected)) {
        send_json(req, PP_TEXT("{\"err\":\"登录选择已失效，请重新登录\"}", "{\"err\":\"Sign-in expired. Sign in again.\"}"));
        return ESP_OK;
    }
    int indices[CFG_MACHINE_MAX];
    int count = form_field(body, "selected", selected, sizeof(selected)) ?
                parse_cloud_selection(selected, s_pending_discovery->count, indices) : 0;
    if (!count) {
        send_json(req, PP_TEXT("{\"err\":\"请选择 1 到 ", "{\"err\":\"Choose 1 to ") STRINGIFY_NUM(CFG_MACHINE_MAX) PP_TEXT(" 台打印机\"}", " printers.\"}"));
    } else if (save_cloud_printers(req, s_pending_discovery, indices, count)) {
        clear_discovery();
    }
    return ESP_OK;
}

// Only the confirmed printer selection commits a newly signed-in account.
static esp_err_t login_handler(httpd_req_t *req)
{
    static char buf[ACCOUNT_FORM_CAP];
    if (read_body(req, buf, sizeof(buf)) < 0) return ESP_FAIL;
    char account[BAMBU_ACCOUNT_CAP], code[8], region_name[8], err[96];
    bool valid = form_field(buf, "region", region_name, sizeof(region_name)) &&
                 form_field(buf, "account", account, sizeof(account)) &&
                 form_field(buf, "code", code, sizeof(code));
    bambu_region_t region = valid ? bambu_region_parse(region_name) : BAMBU_REGION_UNSET;
    if (!valid || !bambu_cloud_account_valid(region, account) || !is_digits(code, 6, 6)) {
        send_json(req, PP_TEXT("{\"err\":\"账号区域、账号或验证码格式不对\"}", "{\"err\":\"Check the region, account and six-digit code.\"}"));
        return ESP_OK;
    }
    if (!ensure_online(region, err, sizeof(err))) {
        snprintf(s_buf, SBUF, "{\"err\":\"%s\"}", err);
        send_json(req, s_buf);
        return ESP_OK;
    }
    clear_discovery();

    char *rsp = malloc(API_RSP_MAX);
    if (!rsp) {
        send_json(req, PP_TEXT("{\"err\":\"内存不足，请重启设备\"}", "{\"err\":\"Memory is low. Restart the Passport.\"}"));
        return ESP_OK;
    }

    int status = bambu_cloud_login(http_call, region, account, code, rsp, API_RSP_MAX);
    ESP_LOGI(TAG, "login HTTP %d", status);
    if (status != 200) {
        cloud_error(req, status, true);
        free(rsp);
        return ESP_OK;
    }

    cJSON *root = cJSON_Parse(rsp);
    if (!root) {
        send_json(req, PP_TEXT("{\"err\":\"登录响应解析失败\"}", "{\"err\":\"Could not read the sign-in response.\"}"));
        free(rsp);
        return ESP_OK;
    }
    cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");

    char token[BAMBU_TOKEN_CAP] = "", uid[33] = "";
    const char *tk = json_gets(root, "accessToken");
    if (!tk) tk = json_gets(data, "accessToken");
    if (tk && bambu_cloud_token_valid(tk)) strlcpy(token, tk, sizeof(token));

    const char *uid_keys[] = { "uid", "userId", "user_id", "userNo",
                               "memberId", "accountId", "openid", "sub" };
    for (size_t i = 0; i < sizeof(uid_keys) / sizeof(uid_keys[0]) && !uid[0]; i++) {
        if (!json_scalar(root, uid_keys[i], uid, sizeof(uid)))
            json_scalar(data, uid_keys[i], uid, sizeof(uid));
    }
    cJSON_Delete(root);

    if (!token[0]) {
        send_json(req, PP_TEXT("{\"err\":\"登录未完成，请核对验证码或使用高级绑定\"}", "{\"err\":\"Sign-in incomplete. Check the code or use advanced setup.\"}"));
        free(rsp);
        return ESP_OK;
    }

    // 登录响应常不带 uid,再从 preferences 接口取。
    // 该响应约 3.6KB,这里只收前 512 字节(uid 在开头),其余丢弃,省堆也避免截断解析失败。
    if (!uid[0]) {
        status = http_call(region, "/design-user-service/my/preference", NULL, token, rsp,
                           region == BAMBU_REGION_GLOBAL ? API_RSP_MAX : 512);
        if (status == 200) uid_from_raw(rsp, uid, sizeof(uid));
        ESP_LOGI(TAG, "preference HTTP %d", status);
    }
    if (!uid[0]) {
        send_json(req, PP_TEXT("{\"err\":\"没取到 User ID，请重试\"}", "{\"err\":\"Could not get the user ID. Try again.\"}"));
        free(rsp);
        return ESP_OK;
    }

    // Allocate the larger reply only for device discovery.
    free(rsp);
    rsp = malloc(BIND_RSP_MAX);
    if (!rsp) {
        send_json(req, PP_TEXT("{\"err\":\"内存不足，无法读取打印机，请重试\"}", "{\"err\":\"Memory is low. Try finding printers again.\"}"));
        return ESP_OK;
    }
    status = bambu_cloud_read_printers(http_call, region, token, rsp, BIND_RSP_MAX);
    cJSON *bind = (status == 200) ? cJSON_ParseWithOpts(rsp, NULL, true) : NULL;
    free(rsp);
    cJSON *devs = bind ? cJSON_GetObjectItemCaseSensitive(bind, "devices") : NULL;
    if (!devs && bind) {
        cJSON *bd = cJSON_GetObjectItemCaseSensitive(bind, "data");
        devs = cJSON_GetObjectItemCaseSensitive(bd, "devices");
    }
    if (!devs || !cJSON_IsArray(devs)) {
        cJSON_Delete(bind);
        send_json(req, PP_TEXT("{\"err\":\"读取打印机列表失败，可重试或手动填写\"}", "{\"err\":\"Could not find printers. Retry or enter them manually.\"}"));
        return ESP_OK;
    }
    int candidates = cJSON_GetArraySize(devs);
    if (candidates > DISCOVERY_LIMIT) candidates = DISCOVERY_LIMIT;
    printer_discovery_t *draft = calloc(1, sizeof(*draft) + (size_t)candidates * sizeof(draft->devices[0]));
    if (!draft) {
        cJSON_Delete(bind);
        send_json(req, PP_TEXT("{\"err\":\"内存不足，无法读取打印机，请重试\"}", "{\"err\":\"Memory is low. Try finding printers again.\"}"));
        return ESP_OK;
    }
    draft->region = region;
    strlcpy(draft->uid, uid, sizeof(draft->uid));
    strlcpy(draft->token, token, sizeof(draft->token));
    collect_cloud_printers(draft, devs, candidates);
    cJSON_Delete(bind);
    if (draft->count == 0) {
        send_json(req, PP_TEXT("{\"err\":\"账号下没有打印机，请先在拓竹 App 绑定\"}", "{\"err\":\"Link a printer in Bambu Handy first.\"}"));
        free(draft);
        return ESP_OK;
    }
    draft->session = ++s_discovery_session;
    draft->expires = esp_timer_get_time() + DISCOVERY_TIMEOUT_US;
    esp_err_t result = send_discovery(req, draft);
    if (result == ESP_OK) s_pending_discovery = draft;
    else free(draft);
    return result;
}

// 删除一组 WiFi(按槽位下标)
static esp_err_t delwifi_handler(httpd_req_t *req)
{
    static char buf[64];
    static char out[64];
    if (read_body(req, buf, sizeof(buf)) < 0) return ESP_FAIL;
    char idx[8];
    form_field(buf, "idx", idx, sizeof(idx));
    if (!idx[0]) {              // 缺参数时 atoi("")=0 会误删槽 0,必须挡住
        send_json(req, PP_TEXT("{\"err\":\"缺少 idx\"}", "{\"err\":\"Missing network index.\"}"));
        return ESP_OK;
    }
    int i = atoi(idx);
    if (i < 0 || i >= CFG_WIFI_MAX) {
        send_json(req, PP_TEXT("{\"err\":\"下标无效\"}", "{\"err\":\"Network index is invalid.\"}"));
        return ESP_OK;
    }
    device_config_t cfg;
    config_load(&cfg);
    cfg.wifi_ssid[i][0] = 0;
    cfg.wifi_pass[i][0] = 0;
    bool ok = config_save_wifi(&cfg);
    ESP_LOGI(TAG, PP_TEXT("WiFi 删除 %s: 槽%d", "Wi-Fi removal %s: slot %d"), ok ? PP_TEXT("成功", "succeeded") : PP_TEXT("失败", "failed"), i);
    snprintf(out, SBUF, "{\"ok\":%d}", ok ? 1 : 0);
    send_json(req, out);
    return ESP_OK;
}

// 保存拓竹账号(WiFi 由 addwifi 单独管理,这里不动 WiFi 槽)
static esp_err_t save_handler(httpd_req_t *req)
{
    device_config_t cfg;
    // URL encoding can triple every input byte. The keys and delimiters fit in 128 bytes.
    size_t maximum = 3 * (sizeof(cfg.bambu_uid) + sizeof(cfg.bambu_token) +
                          sizeof(cfg.bambu_sn) + sizeof(cfg.bambu_name)) + 128;
    if ((size_t)req->content_len > maximum) {
        send_json(req, PP_TEXT("{\"err\":\"表单超过最大长度\"}", "{\"err\":\"The form is too large.\"}"));
        return ESP_OK;
    }
    if (!config_load(&cfg)) {
        send_json(req, PP_TEXT("{\"err\":\"读取原配置失败，请重试\"}", "{\"err\":\"Could not read saved settings. Try again.\"}"));
        return ESP_OK;
    }
    size_t size = (size_t)req->content_len + 1;
    char *buf = malloc(size);
    if (!buf) {
        send_json(req, PP_TEXT("{\"err\":\"内存不足，请重试\"}", "{\"err\":\"Memory is low. Try again.\"}"));
        return ESP_OK;
    }
    if (read_body(req, buf, size) < 0) {
        free(buf);
        return ESP_FAIL;
    }
    char region_name[8], uid[sizeof(cfg.bambu_uid)], token[sizeof(cfg.bambu_token)];
    bool valid = form_field(buf, "region", region_name, sizeof(region_name)) &&
                 form_field(buf, "uid", uid, sizeof(uid)) &&
                 form_field(buf, "token", token, sizeof(token));
    bambu_region_t region = valid ? bambu_region_parse(region_name) : BAMBU_REGION_UNSET;
    valid &= region != BAMBU_REGION_UNSET;
    if (valid) {
        if (token[0]) {
            strlcpy(cfg.bambu_token, token, sizeof(cfg.bambu_token));
        } else if (region != cfg.bambu_region || strcmp(uid, cfg.bambu_uid)) {
            cfg.bambu_token[0] = '\0';
        }
        cfg.bambu_region = region;
        strlcpy(cfg.bambu_uid, uid, sizeof(cfg.bambu_uid));
    }
    for (int i = 0; i < CFG_MACHINE_MAX; i++) {
        char key[8];
        snprintf(key, sizeof(key), "sn%d", i + 1);
        valid &= form_field(buf, key, cfg.bambu_sn[i], sizeof(cfg.bambu_sn[i]));
        snprintf(key, sizeof(key), "name%d", i + 1);
        valid &= form_field(buf, key, cfg.bambu_name[i], sizeof(cfg.bambu_name[i]));
    }
    free(buf);
    if (!valid) {
        send_json(req, PP_TEXT("{\"err\":\"字段编码有误或超过长度限制\"}", "{\"err\":\"A field is invalid or too long.\"}"));
        return ESP_OK;
    }

    int count = 0;
    for (int i = 0; i < CFG_MACHINE_MAX; i++) {
        if (!cfg.bambu_sn[i][0]) continue;
        if (!printer_serial_valid(cfg.bambu_sn[i], sizeof(cfg.bambu_sn[i]))) {
            send_json(req, PP_TEXT("{\"err\":\"打印机序列号格式不正确\"}", "{\"err\":\"Check the printer serial number.\"}"));
            return ESP_OK;
        }
        for (int j = 0; j < count; j++) {
            if (!strcmp(cfg.bambu_sn[i], cfg.bambu_sn[j])) {
                send_json(req, PP_TEXT("{\"err\":\"打印机序列号重复\"}", "{\"err\":\"A printer serial number appears twice.\"}"));
                return ESP_OK;
            }
        }
        if (count != i) {
            memcpy(cfg.bambu_sn[count], cfg.bambu_sn[i], sizeof(cfg.bambu_sn[i]));
            memcpy(cfg.bambu_name[count], cfg.bambu_name[i], sizeof(cfg.bambu_name[i]));
        }
        count++;
    }
    for (int i = count; i < CFG_MACHINE_MAX; i++) {
        cfg.bambu_sn[i][0] = 0;
        cfg.bambu_name[i][0] = 0;
    }

    if (config_wifi_count(&cfg) == 0) {
        send_json(req, PP_TEXT("{\"err\":\"请先在上面添加至少一组 WiFi\"}", "{\"err\":\"Add at least one Wi-Fi network above.\"}"));
        return ESP_OK;
    }
    if (!cfg.bambu_uid[0] || !bambu_cloud_token_valid(cfg.bambu_token) || !count) {
        send_json(req, PP_TEXT("{\"err\":\"请填写 User ID、Token 和至少一台打印机序列号\"}", "{\"err\":\"Enter your user ID, token and at least one printer serial number.\"}"));
        return ESP_OK;
    }

    bool ok = config_save_account(&cfg);
    if (ok) {
        clear_discovery();
        config_mark_provisioned();
    }
    ESP_LOGI(TAG, PP_TEXT("配置保存%s: WiFi=%d 组 机器=%d 台", "Settings save %s: %d networks, %d printers"), ok ? PP_TEXT("成功", "succeeded") : PP_TEXT("失败", "failed"),
             config_wifi_count(&cfg), count);

    if (!ok) {
        send_json(req, PP_TEXT("{\"err\":\"NVS 写入失败,请重试\"}", "{\"err\":\"Could not save settings. Try again.\"}"));
        return ESP_OK;
    }
    send_json(req, "{\"ok\":1}");

    // 屏幕同步提示(网页线程,操作 LVGL 必须加锁)
    if (s_status && bsp_lvgl_lock(500)) {
        lv_label_set_text(s_status, PP_TEXT("已保存,即将重启...", "Saved. Restarting…"));
        lv_obj_set_style_text_color(s_status, lv_color_hex(0x34D97B), 0);
        bsp_lvgl_unlock();
    }
    schedule_restart(3000);
    return ESP_OK;
}

static esp_err_t camera_get_handler(httpd_req_t *req) {
    device_config_t devices;
    config_load_printers(&devices);
    esp_err_t result = json_start_chunks(req, "{\"machines\":[");
    if (result != ESP_OK) return result;
    bool first = true;
    for (int i = 0; i < CFG_MACHINE_MAX; i++) {
        if (!devices.bambu_sn[i][0]) continue;
        camera_config_t camera;
        camera_config_load(devices.bambu_sn[i], &camera);
        char name[(sizeof(devices.bambu_name[0]) - 1) * 6 + 1];
        char host[(sizeof(camera.host) - 1) * 6 + 1];
        char model[(sizeof(camera.model) - 1) * 6 + 1];
        char row[sizeof(name) + sizeof(host) + sizeof(model) + 128];
        json_str(devices.bambu_name[i], name, sizeof(name));
        json_str(camera.host, host, sizeof(host));
        json_str(camera.model, model, sizeof(model));
        int length = snprintf(row, sizeof(row),
            "%s{\"index\":%d,\"name\":\"%s\",\"host\":\"%s\",\"model\":\"%s\",\"mode\":%u,\"has_code\":%s}",
            first ? "" : ",", i, name, host, model, camera.transport, camera.access_code[0] ? "true" : "false");
        if (length < 0 || (size_t)length >= sizeof(row)) return ESP_FAIL;
        result = httpd_resp_send_chunk(req, row, length);
        if (result != ESP_OK) return result;
        first = false;
    }
    return json_finish_chunks(req, "]}");
}

static bool camera_repair_requested(const char *body) {
    // Re-pair is an explicit opt-in. Do not accept suffix keys, truncated
    // values or encoded NULs through the general text-field decoder.
    for (const char *field = body; *field;) {
        const char *end = strchr(field, '&');
        if (!end) end = field + strlen(field);
        size_t length = (size_t)(end - field);
        if (length >= 5 && !memcmp(field, "pair=", 5)) {
            return (length == 6 && field[5] == '1') ||
                   (length == 8 && !memcmp(field + 5, "%31", 3));
        }
        if (!*end) break;
        field = end + 1;
    }
    return false;
}

static esp_err_t camera_save_handler(httpd_req_t *req) {
    char body[512], index[8], host[64], code[34], model[100], mode[8];
    if (req->content_len >= sizeof(body) || read_body(req, body, sizeof(body)) < 0) return ESP_FAIL;
    if (!form_field(body, "idx", index, sizeof(index)) || !form_field(body, "host", host, sizeof(host)) ||
        !form_field(body, "code", code, sizeof(code)) || !form_field(body, "model", model, sizeof(model)) ||
        !form_field(body, "mode", mode, sizeof(mode)) ||
        strlen(index) != 1 || index[0] < '0' || index[0] >= '0'+CFG_MACHINE_MAX ||
        strlen(mode) != 1 || mode[0] < '0' || mode[0] > '2') {
        send_json(req, "{\"err\":\"Invalid printer or camera source\"}"); return ESP_OK;
    }
    for (const char *p = host; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '.' || *p == '-')) {
            send_json(req, "{\"err\":\"Enter a printer IP or hostname, without a URL or port\"}"); return ESP_OK;
        }
    }
    device_config_t devices;
    config_load_printers(&devices);
    const char *serial = devices.bambu_sn[index[0]-'0'];
    if (!serial[0]) { send_json(req, "{\"err\":\"Configure the printer account first\"}"); return ESP_OK; }
    camera_config_t camera;
    if (!camera_config_load(serial, &camera)) {
        send_json(req, "{\"err\":\"Camera configuration could not be read; try again\"}"); return ESP_OK;
    }
    if (camera_repair_requested(body))
        memset(camera.certificate_sha256, 0, sizeof(camera.certificate_sha256));
    strlcpy(camera.host, host, sizeof(camera.host));
    utf8_copy(camera.model, sizeof(camera.model), model);
    camera.transport = mode[0]-'0';
    if (code[0]) {
        if (strlen(code) != 8) { send_json(req, "{\"err\":\"LAN access code must have 8 characters\"}"); return ESP_OK; }
        for (int i = 0; i < 8; i++) if ((unsigned char)code[i] < 33 || (unsigned char)code[i] > 126) {
            send_json(req, "{\"err\":\"Invalid LAN access code\"}"); return ESP_OK;
        }
        strlcpy(camera.access_code, code, sizeof(camera.access_code));
    }
    if (host[0] && !camera.access_code[0]) { send_json(req, "{\"err\":\"Enter the printer LAN access code\"}"); return ESP_OK; }
    if (!camera_config_save(serial, &camera)) { send_json(req, "{\"err\":\"Camera configuration could not be saved\"}"); return ESP_OK; }
    send_json(req, "{\"ok\":1}");
    schedule_restart(3000);
    return ESP_OK;
}

static void start_web(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.stack_size = 8192;         // HTTP 表单 + TLS 握手(12KB 会挤占 TLS 堆内存)
    config.max_uri_handlers = 15;
    config.task_priority = 4;
    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) != ESP_OK) {
        ESP_LOGE(TAG, PP_TEXT("HTTP server 启动失败", "Could not start setup web server"));
        return;
    }
    httpd_uri_t root      = { .uri = "/",          .method = HTTP_GET,  .handler = root_handler,      .user_ctx = NULL };
    httpd_uri_t save      = { .uri = "/save",      .method = HTTP_POST, .handler = save_handler,      .user_ctx = NULL };
    httpd_uri_t scan      = { .uri = "/scan",      .method = HTTP_GET,  .handler = scan_handler,      .user_ctx = NULL };
    httpd_uri_t wifis     = { .uri = "/wifis",     .method = HTTP_GET,  .handler = wifis_handler,     .user_ctx = NULL };
    httpd_uri_t cfg       = { .uri = "/cfg",       .method = HTTP_GET,  .handler = cfg_handler,       .user_ctx = NULL };
    httpd_uri_t addwifi   = { .uri = "/addwifi",   .method = HTTP_POST, .handler = addwifi_handler,   .user_ctx = NULL };
    httpd_uri_t delwifi   = { .uri = "/delwifi",   .method = HTTP_POST, .handler = delwifi_handler,   .user_ctx = NULL };
    httpd_uri_t joinwifi  = { .uri = "/joinwifi",  .method = HTTP_POST, .handler = joinwifi_handler,  .user_ctx = NULL };
    httpd_uri_t netstatus = { .uri = "/netstatus", .method = HTTP_GET,  .handler = netstatus_handler, .user_ctx = NULL };
    httpd_uri_t sendcode  = { .uri = "/sendcode",  .method = HTTP_POST, .handler = sendcode_handler,  .user_ctx = NULL };
    httpd_uri_t login     = { .uri = "/login",     .method = HTTP_POST, .handler = login_handler,     .user_ctx = NULL };
    httpd_uri_t discover  = { .uri = "/discover",  .method = HTTP_POST, .handler = discover_handler,  .user_ctx = NULL };
    httpd_uri_t nettest   = { .uri = "/nettest",   .method = HTTP_GET,  .handler = nettest_handler,   .user_ctx = NULL };
    httpd_uri_t camera_get = { .uri = "/camera", .method = HTTP_GET, .handler = camera_get_handler };
    httpd_uri_t camera_save = { .uri = "/camera", .method = HTTP_POST, .handler = camera_save_handler };
    httpd_register_uri_handler(server, &root);
    httpd_register_uri_handler(server, &save);
    httpd_register_uri_handler(server, &scan);
    httpd_register_uri_handler(server, &wifis);
    httpd_register_uri_handler(server, &cfg);
    httpd_register_uri_handler(server, &addwifi);
    httpd_register_uri_handler(server, &delwifi);
    httpd_register_uri_handler(server, &joinwifi);
    httpd_register_uri_handler(server, &netstatus);
    httpd_register_uri_handler(server, &sendcode);
    httpd_register_uri_handler(server, &login);
    httpd_register_uri_handler(server, &discover);
    httpd_register_uri_handler(server, &nettest);
    httpd_register_uri_handler(server, &camera_get);
    httpd_register_uri_handler(server, &camera_save);
    ESP_LOGI(TAG, "HTTP server started :80");
}

// ------------------------------------------------------------ 对外

bool app_provision_needed(void)
{
    device_config_t cfg;
    if (!config_load(&cfg)) return true;
    if (config_wifi_count(&cfg) > 0 && cfg.bambu_uid[0] &&
        cfg.bambu_token[0] && config_machine_count(&cfg) > 0)
        return false;                                       // NVS 已配好
    // NVS 未配,但 secrets.h 有真值(老机器兼容,刷了硬编码版的直接用)
    if (strncmp(CFG_WIFI_SSID, "YOUR_", 5) != 0 &&
        strncmp(CFG_BAMBU_TOKEN, "paste", 5) != 0)
        return false;
    return true;
}

static bool s_ap_started;

void app_provision_start(void)
{
    if (s_ap_started) return;
    s_ap_started = true;
    ESP_LOGI(TAG, PP_TEXT("进入配网模式", "Entering Setup"));

    // WiFi 依赖 NVS。初始化失败时保留原有账户与 WiFi 配置。
    esp_err_t nvs_r = nvs_flash_init();
    if (nvs_r != ESP_OK) {
        ESP_LOGE(TAG, PP_TEXT("NVS 初始化失败: %s", "Could not open settings: %s"), esp_err_to_name(nvs_r));
        s_ap_started = false;
        return;
    }

    ESP_ERROR_CHECK(esp_netif_init());
    esp_event_loop_create_default();   // 幂等:已建则忽略返回值

    // 已配网机器从菜单进配网:WiFi 驱动已在(STA 可能连着家里 WiFi),
    // 不能再 esp_wifi_init。首次开机走完整初始化。两条路径统一在下面分支里处理。
    wifi_mode_t mode;
    bool wifi_inited = (esp_wifi_get_mode(&mode) == ESP_OK);

    wifi_config_t wcfg = {
        .ap = {
            .ssid = PROV_SSID,
            .ssid_len = (uint8_t)strlen(PROV_SSID),
            .channel = 1,               // AP 信道必须 1-13;APSTA 下驱动会自动跟 STA 同信道
            .password = PROV_PASS,
            .max_connection = 4,
            .authmode = WIFI_AUTH_WPA2_PSK,
        },
    };
    if (!wifi_inited) {
        // 首次开机:驱动未启动,配置先就位再点火,安全路径。
        esp_netif_create_default_wifi_ap();
        esp_netif_create_default_wifi_sta();   // 扫描走 STA,给它 netif
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        ESP_ERROR_CHECK(esp_wifi_init(&cfg));
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wcfg));
        ESP_ERROR_CHECK(esp_wifi_start());

        // 已保存过 WiFi 但账号还没配完(例如上次登录失败后重启):直接连上,
        // 网页一打开就能发验证码,不用重新点第 1 步。
        device_config_t saved;
        config_load(&saved);
        if (saved.wifi_ssid[0][0]) {
            wifi_config_t sc;
            app_wifi_station_config(&sc, saved.wifi_ssid[0], saved.wifi_pass[0]);
            esp_wifi_set_config(WIFI_IF_STA, &sc);
            esp_err_t e = esp_wifi_connect();
            ESP_LOGI(TAG, PP_TEXT("按已存 WiFi 自动连接 %s: %s", "Connecting to saved Wi-Fi %s: %s"),
                     saved.wifi_ssid[0], esp_err_to_name(e));
        }
    } else {
        // 已联网机器从菜单进配网:不能在 STA 运行中直接 set_mode(APSTA) ——
        // 驱动会立刻用内部未配置的 AP 参数拉起 softAP,在 ieee80211_hostap_attach
        // 里空指针崩溃(实测 Guru Load fault / rst:0xc)。必须先停机、配好 AP、再启动。
        // STA 凭据在驱动里保留,start 后手动重连即可恢复家里 WiFi/MQTT。
        if (!esp_netif_get_handle_from_ifkey("WIFI_AP_DEF"))
            esp_netif_create_default_wifi_ap();
        ESP_ERROR_CHECK(esp_wifi_stop());
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wcfg));
        ESP_ERROR_CHECK(esp_wifi_start());
        esp_err_t e = esp_wifi_connect();
        ESP_LOGI(TAG, PP_TEXT("热点已就绪,STA 重连: %s", "Setup hotspot ready. Wi-Fi reconnect: %s"), esp_err_to_name(e));
    }
    ESP_LOGI(TAG, PP_TEXT("softAP 就绪 SSID=%s PASS=%s,手机连后访问 http://192.168.4.1", "Setup hotspot: %s (WPA2: %s). Open http://192.168.4.1"),
             PROV_SSID, PROV_PASS);

    start_web();
}

// ------------------------------------------------------------ 配网指引屏

static lv_obj_t *plabel(lv_obj_t *parent, const char *txt,
                        const lv_font_t *f, uint32_t col)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, txt);
    return l;
}

// 一条步骤:序号(绿色) + 标题(中文),下一行缩进放值(大号等宽字体)
static void step(lv_obj_t *scr, int y, const char *num, const char *title,
                 const char *val, uint32_t val_col)
{
    lv_obj_t *n = plabel(scr, num, &lv_font_montserrat_14, 0x34D97B);
    lv_obj_set_pos(n, 18, y);
    lv_obj_t *t = plabel(scr, title, &font_zh14, 0xE6EDF3);
    lv_obj_set_pos(t, 36, y);
    if (val) {
        lv_obj_t *v = plabel(scr, val, &lv_font_montserrat_20, val_col);
        lv_obj_set_pos(v, 36, y + 18);
    }
}

void app_provision_enter(void)
{
    app_provision_start();   // 菜单入口:热点/网页没起就起(幂等)

    if (s_scr) return;
    s_scr = lv_obj_create(NULL);
    lv_obj_remove_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(0x0B0F16), 0);
    lv_obj_set_style_border_width(s_scr, 0, 0);
    lv_obj_set_style_pad_all(s_scr, 0, 0);

    lv_obj_t *title = plabel(s_scr, PP_TEXT("设备配网", "Wi-Fi Setup"), &font_zh20, 0x34D97B);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 8);
    lv_obj_t *sep = lv_obj_create(s_scr);
    lv_obj_remove_flag(sep, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(sep, 0, 36);
    lv_obj_set_size(sep, 240, 1);
    lv_obj_set_style_bg_color(sep, lv_color_hex(0x1E2A38), 0);
    lv_obj_set_style_border_width(sep, 0, 0);
    lv_obj_set_style_radius(sep, 0, 0);

    step(s_scr, 48,  "1", PP_TEXT("手机连接热点", "Join this hotspot"), PROV_SSID, 0xE6EDF3);
    step(s_scr, 98,  "2", PP_TEXT("热点密码", "Hotspot password"),     PROV_PASS, 0xE6EDF3);
    step(s_scr, 148, "3", PP_TEXT("手机打开网页", "Open this address"),  "192.168.4.1", 0x34D97B);
    step(s_scr, 198, "4", PP_TEXT("网页连WiFi+短信登录", "Join Wi-Fi and sign in"), NULL, 0);

    lv_obj_t *hint = plabel(s_scr, PP_TEXT("全程手机完成，无需电脑；登录后自动填好账号和打印机", "Finish setup on your phone."),
                            &font_zh14, 0x6B7A8C);
    lv_obj_set_width(hint, 220);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_align(hint, LV_ALIGN_TOP_LEFT, 18, 236);

    s_status = plabel(s_scr, PP_TEXT("等待配置...", "Waiting for setup..."), &font_zh14, 0x6B7A8C);
    lv_obj_align(s_status, LV_ALIGN_BOTTOM_MID, 0, -14);

    lv_screen_load(s_scr);
}

void app_provision_exit(void)
{
    if (!s_scr) return;
    lv_obj_delete(s_scr);
    s_scr = NULL;
    s_status = NULL;
}

void app_provision_key(bsp_btn_t btn, bsp_btn_ev_t ev)
{
    (void)btn; (void)ev;   // 配网页无按键交互
}
