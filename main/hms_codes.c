// main/hms_codes.c —— 精简 HMS 错误码 → 中文描述表。
// 数据源:PrintSphere error_lookup.tsv(拓竹官方机端描述),按 X2D 常见场景挑选,
// 描述均为 GB2312 一级汉字,直接命中已嵌入的中文字体。
#include "hms_codes.h"

#include <stdio.h>
#include <string.h>

typedef struct { uint32_t code; const char *text; } hms_entry_t;

static const hms_entry_t HMS_TABLE[] = {
    { 0x03004000, "Z homing failed. Print stopped." },
    { 0x03004001, "Nozzle cooldown timed out." },
    { 0x03004002, "Bed leveling failed. Print stopped." },
    { 0x03004005, "Hotend fan speed out of range." },
    { 0x03004006, "Nozzle clogged." },
    { 0x03004008, "AMS filament change failed." },
    { 0x03004009, "XY homing failed." },
    { 0x0300400C, "Job canceled." },
    { 0x0300400D, "Print recovery failed after power loss." },
    { 0x03004010, "Nozzle offset calibration failed." },
    { 0x03004042, "Door or lid open. Print stopped." },
    { 0x0300404D, "Nozzle, bed or chamber too hot." },

    { 0x03008000, "Paused for an unknown reason." },
    { 0x03008001, "Paused by user." },
    { 0x03008002, "First-layer defect. Check print." },
    { 0x03008003, "AI monitoring detected a print issue." },
    { 0x03008004, "Out of filament. Replace spool." },
    { 0x03008005, "Toolhead cover came off." },
    { 0x03008006, "Build plate not detected." },
    { 0x03008007, "Power lost during print." },
    { 0x03008008, "Nozzle temperature fault." },
    { 0x03008009, "Bed temperature fault." },
    { 0x0300800A, "Waste buildup. Clear the chute." },
    { 0x0300800B, "Cutter stuck." },
    { 0x0300800C, "Recovered from skipped steps. Check print." },
    { 0x0300800D, "Extrusion fault. Check print." },
    { 0x0300800E, "Print file unavailable." },
    { 0x0300800F, "Door open. Print paused." },
    { 0x03008010, "Hotend fan fault." },
    { 0x03008011, "Build plate differs from G-code." },
    { 0x03008013, "Pause requested by print file." },
    { 0x03008014, "Check nozzle and build plate." },
    { 0x03008015, "External spool empty." },
    { 0x03008016, "Filament clog in nozzle." },
    { 0x03008017, "Object detected on build plate." },
    { 0x03008018, "Chamber temperature fault." },
    { 0x03008019, "Build plate missing." },
    { 0x0300801A, "Extrusion error. Check printer." },
    { 0x0300801C, "High extrusion resistance. Check for clog." },
    { 0x0300801E, "Extruder motor overloaded." },
    { 0x03008044, "Fire detected in chamber." },
    { 0x03008062, "Chamber too hot. Check room temperature." },
    { 0x03008063, "Chamber too hot. Open lid to cool." },
    { 0x03008065, "Main controller too hot." },
    { 0x0300806E, "Nozzle heater fault. Turn power off." },
    { 0x0300806F, "Bed heating fault. Turn power off." },
    { 0x0300C056, "Fire warning detected." },

    { 0x05004001, "Bambu Cloud connection failed." },
    { 0x05004002, "Unsupported print file path." },
    { 0x05004003, "Could not read print file." },
    { 0x05004004, "Printer busy. Try again." },
    { 0x05004006, "Storage full." },
    { 0x05004008, "Could not start print." },
    { 0x0500400E, "Print canceled." },
};

const char *hms_lookup(uint32_t code, char *buf, size_t n)
{
    for (size_t i = 0; i < sizeof(HMS_TABLE) / sizeof(HMS_TABLE[0]); i++) {
        if (HMS_TABLE[i].code == code) return HMS_TABLE[i].text;
    }
    snprintf(buf, n, "HMS %08X", (unsigned)code);
    return buf;
}
