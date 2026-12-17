#pragma once

#ifdef PRINTPET_ENGLISH
#define PP_TEXT(chinese, english) english
#else
#define PP_TEXT(chinese, english) chinese
#endif
