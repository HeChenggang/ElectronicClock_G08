#include "touch.h"
#include "main.h"
#include "lcd.h"

/* EmbedFire F103 Guide, XPT2046 software SPI, mode 0. */
#define CS GPIO_PIN_13  /* PD */
#define CLK GPIO_PIN_0  /* PE */
#define DIN GPIO_PIN_2
#define DOUT GPIO_PIN_3
#define PEN GPIO_PIN_4
#define CAL_MAGIC 0xA641u

static TouchPoint anchors[3];
const TouchPoint touch_targets[4]={{24,24},{296,24},{24,216},{296,216}};

void Touch_Init(void)
{
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_GPIOE_CLK_ENABLE();
    GPIOD->BSRR=CS;
    GPIOE->BRR=CLK|DIN;
    GPIO_InitTypeDef io={.Pin=CS,.Mode=GPIO_MODE_OUTPUT_PP,.Speed=GPIO_SPEED_FREQ_HIGH};
    HAL_GPIO_Init(GPIOD,&io);
    io.Pin=CLK|DIN;
    HAL_GPIO_Init(GPIOE,&io);
    io.Pin=PEN|DOUT;
    io.Mode=GPIO_MODE_INPUT;
    io.Pull=GPIO_PULLUP;
    HAL_GPIO_Init(GPIOE,&io);
    if (BKP->DR4==CAL_MAGIC) {
        anchors[0]=(TouchPoint){BKP->DR5,BKP->DR6};
        anchors[1]=(TouchPoint){BKP->DR7,BKP->DR8};
        anchors[2]=(TouchPoint){BKP->DR9,BKP->DR10};
    }
}

static void delay_us(void)
{
    uint16_t start=TIM2->CNT;
    while ((uint16_t)(TIM2->CNT-start)<1u) {}
}

static unsigned adc(unsigned command)
{
    GPIOD->BRR=CS;
    for (unsigned mask=128;mask;mask>>=1) {
        GPIOE->BSRR=(command&mask)?DIN:(DIN<<16);
        delay_us();
        GPIOE->BSRR=CLK;
        delay_us();
        GPIOE->BRR=CLK;
    }
    unsigned data=0;
    for (unsigned i=0;i<16;i++) {
        delay_us();
        GPIOE->BSRR=CLK;
        delay_us();
        data=(data<<1) | !!(GPIOE->IDR&DOUT);
        GPIOE->BRR=CLK;
    }
    GPIOD->BSRR=CS;
    delay_us();
    return (data>>3)&4095u;
}

static bool sample(unsigned command,int32_t *value)
{
    unsigned sorted[5];
    adc(command); /* Discard first conversion after changing axes. */
    for (unsigned i=0;i<5;i++) {
        unsigned v=adc(command);
        unsigned j=i;
        while (j && sorted[j-1]>v) {
            sorted[j]=sorted[j-1];
            --j;
        }
        sorted[j]=v;
    }
    /* A single spike on light contact should not veto the whole tap. */
    *value=sorted[2];
    return sorted[1]>0 && sorted[3]<4095 && sorted[3]-sorted[1]<120;
}

enum { POLL_MS=2, PRESS_MS=4, RELEASE_MS=12, HOLD_MS=10 };

TouchEvent Touch_Poll(TouchPoint *raw)
{
    static uint32_t last,changed,sampled;
    static bool down,reported;
    uint32_t now=HAL_GetTick();
    if (now-last<POLL_MS) return TOUCH_NONE;
    last=now;
    bool pressed=!(GPIOE->IDR&PEN);
    if (pressed!=down) { down=pressed; changed=now; }
    if (!down) {
        if (now-changed>=RELEASE_MS) reported=false;
        return TOUCH_NONE;
    }
    if (now-changed<PRESS_MS || (reported && now-sampled<HOLD_MS))
        return TOUCH_NONE;
    sampled=now;
    if (!sample(0xd0,&raw->x) || !sample(0x90,&raw->y) || (GPIOE->IDR&PEN))
        return TOUCH_NONE;
    if (reported) return TOUCH_HOLD;
    reported=true;
    return TOUCH_PRESS;
}

/* Solve in the basis formed by the top and left edges, including axis swaps. */
static bool project(const TouchPoint *a,TouchPoint raw,TouchPoint *p)
{
    int32_t ux=a[1].x-a[0].x, uy=a[1].y-a[0].y;
    int32_t vx=a[2].x-a[0].x, vy=a[2].y-a[0].y;
    int32_t x=raw.x-a[0].x, y=raw.y-a[0].y;
    int32_t det=ux*vy-uy*vx;
    if (det>-2000000 && det<2000000) return false;
    p->x=24+(int64_t)272*(x*vy-y*vx)/det;
    p->y=24+(int64_t)192*(ux*y-uy*x)/det;
    return true;
}

bool Touch_IsCalibrated(void)
{
    TouchPoint p;
    return project(anchors,anchors[0],&p);
}

bool Touch_Map(TouchPoint raw,TouchPoint *pixel)
{
    /* Allow small calibration errors along the outer edge of the buttons. */
    const int32_t margin=8, width=LCD_WIDTH, height=LCD_HEIGHT;
    if (!project(anchors,raw,pixel) || pixel->x < -margin || pixel->y < -margin ||
        pixel->x>=width+margin || pixel->y>=height+margin) return false;
    if (pixel->x<0) pixel->x=0;
    if (pixel->y<0) pixel->y=0;
    if (pixel->x>=width) pixel->x=width-1;
    if (pixel->y>=height) pixel->y=height-1;
    return true;
}

bool Touch_Calibrate(const TouchPoint s[4])
{
    TouchPoint check;
    if (!project(s,s[3],&check) || check.x<280 || check.x>312 ||
        check.y<200 || check.y>232) return false;
    BKP->DR4=0;
    BKP->DR5=s[0].x; BKP->DR6=s[0].y;
    BKP->DR7=s[1].x; BKP->DR8=s[1].y;
    BKP->DR9=s[2].x; BKP->DR10=s[2].y;
    BKP->DR4=CAL_MAGIC;
    for (unsigned i=0;i<3;i++) anchors[i]=s[i];
    return true;
}
