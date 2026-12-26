#include "infrared.h"
#include "clock_ui.h"
#include "tim.h"

#define IR_DEBOUNCE_MS 250u
#define IR_HOLD_MS 500u
#define IR_REPEAT_INTERVAL_MS 100u
#define IR_RELEASE_MS 160u

/* PE5 falling edges delimit the leader and individual NEC bit periods.
 * TIM2 is a shared free-running 1 MHz counter, never reset here. */
static uint16_t previous_us;
static uint32_t previous_ms, frame, last_valid_ms;
static uint32_t press_ms, last_repeat_ms;
static uint8_t bit_count, last_command;
static bool receiving, repeat_valid, have_command;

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
    ir_period_us[ir_edges%128u]=gap>35 ? UINT16_MAX : delta;
    ++ir_edges;
    if (gap>35) { receiving=false; return; }
    if (!receiving && delta>=10000 && delta<=12200 && repeat_valid &&
        ms-last_valid_ms<=IR_RELEASE_MS) {
        /* Early repeat frames keep the hold alive without adjusting the UI. */
        last_valid_ms=ms;
        if (ms-press_ms>=IR_HOLD_MS && ms-last_repeat_ms>=IR_REPEAT_INTERVAL_MS) {
            last_repeat_ms=ms;
            enqueue(last_command,true);
        }
        return;
    }
    if (delta>=4200 && delta<=25000) {
        frame=0; bit_count=0; receiving=true; repeat_valid=false;
        return;
    }
    if (!receiving) return;
    if (delta>=2050 && delta<=3300) frame|=1UL<<bit_count;
    else if (delta<800 || delta>=2050) { receiving=false; return; }
    if (++bit_count==32) {
        receiving=false;
        uint8_t command=(uint8_t)(frame>>16);
        if ((uint8_t)(command^(frame>>24))!=0xffu) return;
        ir_history[ir_frames%32]=frame;
        ++ir_frames;
        /* Use reception time so a busy foreground cannot merge separate taps.
         * Even a duplicate refreshes the window for subsequent NEC repeats. */
        bool duplicate=have_command && command==last_command &&
                       ms-last_valid_ms<IR_DEBOUNCE_MS;
        /* A fresh full frame starts a new hold even if its tap is debounced. */
        press_ms=last_repeat_ms=ms;
        last_valid_ms=ms; last_command=command; repeat_valid=true;
        have_command=true;
        if (!duplicate) enqueue(command,false);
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
