#pragma once

#include <stdbool.h>
#include <stdint.h>

#define BAMBU_AMS_MAX 4
#define BAMBU_HT_MAX 8
#define BAMBU_HT_FIRST_ID 128

static inline int bambu_ht_index(int id)
{
    return id >= BAMBU_HT_FIRST_ID && id < BAMBU_HT_FIRST_ID + BAMBU_HT_MAX
        ? id - BAMBU_HT_FIRST_ID : -1;
}

// Fleet Hub AMS presence mask: ordinary AMS/Pro at bits 0–3, HT at 4–11.
static inline bool bambu_ams_present(uint32_t mask, int id)
{
    if (id >= 0 && id < BAMBU_AMS_MAX) return (mask & (1u << id)) != 0;
    int index = bambu_ht_index(id);
    return index >= 0 && (mask & (1u << (BAMBU_AMS_MAX + index))) != 0;
}

static inline bool bambu_ht_active(int selected, int index)
{
    int id = BAMBU_HT_FIRST_ID + index;
    return selected == id || selected == (id << 8);
}
