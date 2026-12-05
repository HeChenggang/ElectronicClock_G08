#include "infrared.h"
#include "clock_ui.h"
#include "tim.h"

/* PE5 falling edges delimit the leader and individual NEC bit periods.
 * TIM2 is a shared free-running 1 MHz counter, never reset here. */
static uint16_t previous_us;
static uint32_t previous_ms, frame, last_valid_ms;
static uint8_t bit_count, last_command;
static bool receiving, repeat_valid;

/* Last full frames in chronological order (low byte first), for SWD key mapping. */
static volatile uint32_t ir_history[32], ir_frames;
/* Circular edge trace for diagnosing receivers that do not yield a valid frame.
 * 0xffff marks the first falling edge after an idle gap. */
static volatile uint16_t ir_period_us[128];
static volatile uint32_t ir_edges;
typedef struct { uint8_t command; bool repeat; } Event;
static volatile Event queue[8];
static volatile uint8_t head, tail;

static void enqueue(uint8_t command, bool repeat)
{
    uint8_t next=(head+1u)%8u;
    if (next==tail) return;
    queue[head]=(Event){command,repeat};
    head=next;
}

void HAL_GPIO_EXTI_Callback(uint16_t pin)
{
    if (pin!=IR_RX_Pin) return;
    uint16_t us=(uint16_t)TIM2->CNT;
    uint32_t ms=HAL_GetTick();
    uint16_t delta=(uint16_t)(us-previous_us);
    uint32_t gap=ms-previous_ms;
    previous_us=us;
    previous_ms=ms;
    ir_period_us[ir_edges%128u]=gap>18 ? UINT16_MAX : delta;
    ++ir_edges;
    if (gap>18) { receiving=false; return; }
    if (delta>=12400 && delta<=14600) {
        frame=0; bit_count=0; receiving=true; repeat_valid=false;
        return;
    }
    if (!receiving && delta>=10400 && delta<=12000 && repeat_valid &&
        ms-last_valid_ms<=155) {
        enqueue(last_command,true);
        last_valid_ms=ms;
        return;
    }
    if (!receiving) return;
    if (delta>=1800 && delta<=2700) frame|=1UL<<bit_count;
    else if (delta<800 || delta>1500) { receiving=false; return; }
    if (++bit_count==32) {
        receiving=false;
        uint8_t command=(uint8_t)(frame>>16);
        if ((uint8_t)(command^(frame>>24))!=0xffu) return;
        ir_history[ir_frames%32]=frame;
        ++ir_frames;
        last_valid_ms=ms; last_command=command; repeat_valid=true;
        enqueue(command,false);
    }
}

void Infrared_Poll(void)
{
    /* NEC command byte in wire order (LSB first). */
    static const struct { uint8_t command; ClockKey key; } map[]={
        {0x45,CLOCK_POWER},{0x47,CLOCK_MODE},{0x0d,CLOCK_MUTE},
        {0x09,CLOCK_NEXT},{0x40,CLOCK_PLUS},{0x19,CLOCK_MINUS},
        {0x16,CLOCK_0},{0x0c,CLOCK_1},{0x18,CLOCK_2},{0x5e,CLOCK_3},
        {0x08,CLOCK_4},{0x1c,CLOCK_5},{0x5a,CLOCK_6},{0x42,CLOCK_7},
        {0x52,CLOCK_8},{0x4a,CLOCK_9}
    };
    static bool repeat_allowed;
    while (tail!=head) {
        Event e=queue[tail];
        tail=(tail+1u)%8u;
        if (!e.repeat) repeat_allowed=false;
        for (unsigned i=0;i<sizeof(map)/sizeof(map[0]);++i) {
            if (map[i].command!=e.command) continue;
            ClockKey key=map[i].key;
            if (!e.repeat) {
                repeat_allowed=(key==CLOCK_PLUS || key==CLOCK_MINUS) && ClockUI_CanAdjust();
                ClockUI_Key(key);
            } else if (repeat_allowed && ClockUI_CanAdjust()) ClockUI_Key(key);
            break;
        }
    }
}
