// main/hms_codes.c —— 精简 HMS 错误码 → 中文描述表。
// 数据源:PrintSphere error_lookup.tsv(拓竹官方机端描述),按 X2D 常见场景挑选,
// 描述均为 GB2312 一级汉字,直接命中已嵌入的中文字体。
#include "printpet_text.h"
#include "hms_codes.h"

#include <stdio.h>
#include <string.h>

typedef struct { uint32_t code; const char *text; } hms_entry_t;

static const hms_entry_t HMS_TABLE[] = {
    { 0x03004000, PP_TEXT("Z 轴归零失败,任务已停止", "Z homing failed. Print stopped.") },
    { 0x03004001, PP_TEXT("归零前喷嘴冷却超时", "Nozzle cooldown timed out.") },
    { 0x03004002, PP_TEXT("自动调平失败,任务已停止", "Bed leveling failed. Print stopped.") },
    { 0x03004005, PP_TEXT("热端冷却风扇速度异常", "Hotend fan speed out of range.") },
    { 0x03004006, PP_TEXT("喷嘴堵塞", "Nozzle clogged.") },
    { 0x03004008, PP_TEXT("AMS 换料失败", "AMS filament change failed.") },
    { 0x03004009, PP_TEXT("XY 轴归零失败", "XY homing failed.") },
    { 0x0300400C, PP_TEXT("任务已取消", "Job canceled.") },
    { 0x0300400D, PP_TEXT("断电后恢复打印失败", "Print recovery failed after power loss.") },
    { 0x03004010, PP_TEXT("喷嘴偏移校准失败", "Nozzle offset calibration failed.") },
    { 0x03004042, PP_TEXT("舱门或顶盖打开,任务中止", "Door or lid open. Print stopped.") },
    { 0x0300404D, PP_TEXT("喷嘴/热床/腔温过高", "Nozzle, bed or chamber too hot.") },

    { 0x03008000, PP_TEXT("已暂停(原因未知)", "Paused for an unknown reason.") },
    { 0x03008001, PP_TEXT("已暂停(用户操作)", "Paused by user.") },
    { 0x03008002, PP_TEXT("首层有缺陷,请检查模型", "First-layer defect. Check print.") },
    { 0x03008003, PP_TEXT("AI 监控发现打印异常", "AI monitoring detected a print issue.") },
    { 0x03008004, PP_TEXT("耗材用尽,请更换", "Out of filament. Replace spool.") },
    { 0x03008005, PP_TEXT("工具头前盖脱落", "Toolhead cover came off.") },
    { 0x03008006, PP_TEXT("未检测到打印板", "Build plate not detected.") },
    { 0x03008007, PP_TEXT("断电,有未完成打印", "Power lost during print.") },
    { 0x03008008, PP_TEXT("喷嘴温度异常", "Nozzle temperature fault.") },
    { 0x03008009, PP_TEXT("热床温度异常", "Bed temperature fault.") },
    { 0x0300800A, PP_TEXT("废料堆积,请清理", "Waste buildup. Clear the chute.") },
    { 0x0300800B, PP_TEXT("切刀卡住", "Cutter stuck.") },
    { 0x0300800C, PP_TEXT("丢步已自动恢复,请检查", "Recovered from skipped steps. Check print.") },
    { 0x0300800D, PP_TEXT("挤出异常,请检查", "Extrusion fault. Check print.") },
    { 0x0300800E, PP_TEXT("打印文件不可用", "Print file unavailable.") },
    { 0x0300800F, PP_TEXT("舱门未关,已暂停", "Door open. Print paused.") },
    { 0x03008010, PP_TEXT("热端冷却风扇异常", "Hotend fan fault.") },
    { 0x03008011, PP_TEXT("打印板与 G 代码不符", "Build plate differs from G-code.") },
    { 0x03008013, PP_TEXT("文件内置暂停指令", "Pause requested by print file.") },
    { 0x03008014, PP_TEXT("喷嘴沾料或打印板未装好", "Check nozzle and build plate.") },
    { 0x03008015, PP_TEXT("外部料筒耗材用尽", "External spool empty.") },
    { 0x03008016, PP_TEXT("喷嘴被耗材堵住", "Filament clog in nozzle.") },
    { 0x03008017, PP_TEXT("热床上检测到异物", "Object detected on build plate.") },
    { 0x03008018, PP_TEXT("腔温异常", "Chamber temperature fault.") },
    { 0x03008019, PP_TEXT("未放置打印板", "Build plate missing.") },
    { 0x0300801A, PP_TEXT("挤出错误,请排查", "Extrusion error. Check printer.") },
    { 0x0300801C, PP_TEXT("挤出阻力异常,可能堵料", "High extrusion resistance. Check for clog.") },
    { 0x0300801E, PP_TEXT("挤出电机过载", "Extruder motor overloaded.") },
    { 0x03008044, PP_TEXT("腔体检测到火警", "Fire detected in chamber.") },
    { 0x03008062, PP_TEXT("腔温过高(环境温度高)", "Chamber too hot. Check room temperature.") },
    { 0x03008063, PP_TEXT("腔温过高,请开盖散热", "Chamber too hot. Open lid to cool.") },
    { 0x03008065, PP_TEXT("主控模块温度过高", "Main controller too hot.") },
    { 0x0300806E, PP_TEXT("喷嘴加热异常,请断电", "Nozzle heater fault. Turn power off.") },
    { 0x0300806F, PP_TEXT("热床异常升温,请断电", "Bed heating fault. Turn power off.") },
    { 0x0300C056, PP_TEXT("检测到轻微火警", "Fire warning detected.") },

    { 0x05004001, PP_TEXT("拓竹云连接失败", "Bambu Cloud connection failed.") },
    { 0x05004002, PP_TEXT("打印文件路径不支持", "Unsupported print file path.") },
    { 0x05004003, PP_TEXT("文件解析失败", "Could not read print file.") },
    { 0x05004004, PP_TEXT("设备忙,请稍后再试", "Printer busy. Try again.") },
    { 0x05004006, PP_TEXT("存储空间不足", "Storage full.") },
    { 0x05004008, PP_TEXT("启动打印失败", "Could not start print.") },
    { 0x0500400E, PP_TEXT("打印已取消", "Print canceled.") },
};

const char *hms_lookup(uint32_t code, char *buf, size_t n)
{
    for (size_t i = 0; i < sizeof(HMS_TABLE) / sizeof(HMS_TABLE[0]); i++) {
        if (HMS_TABLE[i].code == code) return HMS_TABLE[i].text;
    }
    snprintf(buf, n, "HMS %08X", (unsigned)code);
    return buf;
}
