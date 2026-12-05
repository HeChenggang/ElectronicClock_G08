#ifndef CLOCK_UI_H
#define CLOCK_UI_H

#include <stdbool.h>
#include <stdint.h>

typedef enum { CLOCK_MODE, CLOCK_NEXT, CLOCK_PLUS, CLOCK_MINUS, CLOCK_MUTE,
               CLOCK_POWER, CLOCK_0, CLOCK_1, CLOCK_2, CLOCK_3, CLOCK_4,
               CLOCK_5, CLOCK_6, CLOCK_7, CLOCK_8, CLOCK_9 } ClockKey;
bool ClockUI_CanAdjust(void);

void ClockUI_Init(void);
void ClockUI_Poll(void);
/* Foreground input entry point shared by the four keys and a remote decoder. */
void ClockUI_Key(ClockKey key);
/* Foreground update; an invalid sample displays dashes. */
void ClockUI_Environment(bool valid, int8_t celsius, uint8_t humidity);

#endif
