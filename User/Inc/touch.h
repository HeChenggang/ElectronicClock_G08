#ifndef TOUCH_H
#define TOUCH_H
#include <stdbool.h>
#include <stdint.h>

typedef struct { int32_t x, y; } TouchPoint;
typedef enum { TOUCH_NONE, TOUCH_PRESS, TOUCH_HOLD } TouchEvent;
void Touch_Init(void);
/* Poll after TIM2 has started. Coordinates are raw ADC readings. */
TouchEvent Touch_Poll(TouchPoint *raw);
bool Touch_IsCalibrated(void);
bool Touch_Map(TouchPoint raw, TouchPoint *pixel);
extern const TouchPoint touch_targets[4];
bool Touch_Calibrate(const TouchPoint samples[4]);
#endif
