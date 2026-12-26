#include "clock_ui.h"
#include "lcd.h"
#include "touch.h"
#include "main.h"
#include "clock_glyphs.inc"

/* RGB565 palette: warm paper, ink, teal and subdued blue-gray. */
enum { PAPER=0xffbb, INK=0x10e4, TEAL=0x03cb, MUTED=0x4269, LINE=0xce77, WHITE=0xffff };
typedef struct { unsigned year, month, day, hour, minute, second, weekday; } DateTime;
typedef struct { unsigned hour, minute; bool enabled, chime; } Alarm;
typedef enum { HOME, SET_TIME, SET_ALARM } Page;
static Page page;
static unsigned field;
static DateTime draft, original;
static Alarm alarm, edit_alarm;
static uint32_t last_input, shown_counter;
static bool calibrated, env_valid;
static int8_t temperature;
static uint8_t humidity;
typedef enum { QUIET, CLICK, CHIME, RING } Sound;
static Sound sound;
static uint32_t sound_start, checked_minute, last_alarm_minute=UINT32_MAX;
static bool key_muted;
static bool beep_on;

static void drive_buzzer(bool enabled)
{
    if (enabled==beep_on) return;
    HAL_GPIO_WritePin(BEEP_GPIO_Port,BEEP_Pin,enabled?GPIO_PIN_SET:GPIO_PIN_RESET);
    beep_on=enabled;
}

static void start_sound(Sound next)
{
    sound=next;
    sound_start=HAL_GetTick();
    drive_buzzer(next!=QUIET);
}

static void update_sound(void)
{
    if (sound==QUIET) return;
    uint32_t elapsed=HAL_GetTick()-sound_start;
    bool on=true;
    switch (sound) {
    case CLICK: if (elapsed>=30) sound=QUIET; break;
    case CHIME:
        if (elapsed>=320) sound=QUIET;
        on=elapsed<90 || elapsed>=230;
        break;
    case RING:
        if (elapsed>=60000) sound=QUIET;
        on=elapsed%800<250;
        break;
    default: break;
    }
    drive_buzzer(on && sound!=QUIET);
}

/* RTC counter is seconds since 2000-01-01 (Saturday). */
static uint32_t counter(void)
{
    uint32_t high, low;
    do {
        high = RTC->CNTH;
        low = RTC->CNTL;
    } while (high != RTC->CNTH);
    return (high << 16) | low;
}

static unsigned month_days(unsigned year, unsigned month)
{
    static const uint8_t days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return days[month-1] + (month == 2 && leap);
}

static DateTime decode(uint32_t seconds)
{
    unsigned days = seconds / 86400u;
    DateTime t = {2000,1,1,seconds/3600u%24,seconds/60u%60,seconds%60,(days+6)%7};
    while (days >= 365 + (month_days(t.year,2)==29)) {
        days -= 365 + (month_days(t.year,2)==29);
        ++t.year;
    }
    while (days >= month_days(t.year,t.month))
        days -= month_days(t.year,t.month++);
    t.day = days + 1;
    return t;
}

static uint32_t encode(DateTime t)
{
    uint32_t days = t.day - 1;
    for (unsigned y=2000; y<t.year; ++y) days += 365 + (month_days(y,2)==29);
    for (unsigned m=1; m<t.month; ++m) days += month_days(t.year,m);
    return ((days*24+t.hour)*60+t.minute)*60+t.second;
}

static bool wait_rtc(void)
{
    uint32_t start = HAL_GetTick();
    while (!(RTC->CRL & RTC_CRL_RTOFF))
        if (HAL_GetTick()-start >= 100) return false;
    return true;
}

static bool save_time(void)
{
    DateTime now = decode(counter());
    bool time_changed = original.hour != draft.hour || original.minute != draft.minute;
    bool date_changed = original.year != draft.year || original.month != draft.month ||
                        original.day != draft.day;
    if (calibrated && !time_changed && !date_changed) return true;
    if (date_changed || !calibrated) {
        now.year=draft.year; now.month=draft.month; now.day=draft.day;
    }
    if (time_changed || !calibrated) {
        now.hour=draft.hour; now.minute=draft.minute; now.second=0;
    }
    uint32_t value=encode(now);
    if (!wait_rtc()) return false;
    SET_BIT(RTC->CRL,RTC_CRL_CNF);
    RTC->CNTH=value>>16;
    RTC->CNTL=value&0xffff;
    CLEAR_BIT(RTC->CRL,RTC_CRL_CNF);
    if (!wait_rtc()) return false;
    BKP->DR1=0xc108;
    calibrated=true;
    checked_minute=value/60u;
    return true;
}

/* One glyph uses a 16x18 tile; stream it directly without a full framebuffer. */
static void text(unsigned x, unsigned y, const uint16_t *s, uint16_t fg, uint16_t bg)
{
    uint16_t tile[18*16];
    while (*s) {
        unsigned lo=0, hi=sizeof(glyphs)/sizeof(glyphs[0]);
        while (lo<hi) {
            unsigned mid=(lo+hi)/2;
            if (glyphs[mid].code < *s) lo=mid+1; else hi=mid;
        }
        if (lo<sizeof(glyphs)/sizeof(glyphs[0]) && glyphs[lo].code==*s) {
            unsigned w=glyphs[lo].width;
            for (unsigned r=0;r<18;++r)
                for (unsigned c=0;c<w;++c)
                    tile[r*w+c]=(glyphs[lo].rows[r] & (0x8000u>>c)) ? fg:bg;
            LCD_DrawBitmap(x,y,w,18,tile);
            x+=w;
        }
        ++s;
    }
}

static void number(unsigned x,unsigned y,unsigned value,unsigned digits,uint16_t fg,uint16_t bg)
{
    uint16_t buf[5]={0};
    for (unsigned i=digits;i>0;--i) { buf[i-1]='0'+value%10; value/=10; }
    text(x,y,buf,fg,bg);
}

static void digit(unsigned x,unsigned y,unsigned n)
{
    static const uint8_t mask[]={0x3f,6,0x5b,0x4f,0x66,0x6d,0x7d,7,0x7f,0x6f};
    static const uint8_t bars[][4]={{5,0,34,7},{38,5,7,29},{38,40,7,29},
        {5,67,34,7},{0,40,7,29},{0,5,7,29},{5,34,34,7}};
    for (unsigned i=0;i<7;++i)
        LCD_FillRect(x+bars[i][0],y+bars[i][1],bars[i][2],bars[i][3],
                     mask[n]&(1u<<i)?INK:PAPER);
}

static void large_time(unsigned h,unsigned m)
{
    digit(16,63,h/10); digit(69,63,h%10);
    LCD_FillRect(125,82,7,7,TEAL); LCD_FillRect(125,112,7,7,TEAL);
    digit(145,63,m/10); digit(198,63,m%10);
}

static void climate(void)
{
    LCD_FillRect(0,157,320,42,PAPER);
    text(16,172,u"温度",MUTED,PAPER); text(169,172,u"湿度",MUTED,PAPER);
    if (env_valid) {
        unsigned v=temperature<0 ? -(int)temperature : temperature;
        if (temperature<0) text(53,172,u"-",INK,PAPER);
        number(63,172,v,v>=100?3:2,INK,PAPER);
        number(213,172,humidity,humidity==100?3:2,INK,PAPER);
    } else {
        text(63,172,u"--",MUTED,PAPER); text(213,172,u"--",MUTED,PAPER);
    }
    text(96,172,u"°C",MUTED,PAPER); text(247,172,u"%",MUTED,PAPER);
}

enum { FOOT_Y=200, BUTTON_W=80 };
static void footer(void)
{
    LCD_FillRect(0,FOOT_Y,320,40,INK);
    if (sound==RING) {
        text(88,211,u"闹钟响铃，点按停止",WHITE,INK);
    } else if (page==HOME) {
        LCD_FillRect(0,FOOT_Y,100,40,TEAL);
        LCD_FillRect(199,FOOT_Y,1,40,LINE);
        text(34,211,u"校时",WHITE,TEAL);
        text(134,211,u"闹钟",WHITE,INK);
        text(228,211,key_muted?u"按键音关":u"按键音开",WHITE,INK);
    } else {
        LCD_FillRect(0,FOOT_Y,BUTTON_W,40,TEAL);
        for (unsigned i=2;i<4;i++) LCD_FillRect(i*BUTTON_W,FOOT_Y,1,40,LINE);
        text(8,211,page==SET_TIME?u"保存继续":u"保存返回",WHITE,TEAL);
        text(96,211,u"下一项",WHITE,INK);
        text(182,211,u"+ 增",WHITE,INK);
        text(262,211,u"- 减",WHITE,INK);
    }
}

static void render_home(bool full)
{
    uint32_t value=counter();
    DateTime t=decode(value), prev=decode(shown_counter);
    if (full || value/86400!=shown_counter/86400) {
        uint16_t weekday[]={u'星',u'期',u"日一二三四五六"[t.weekday],0};
        number(14,12,t.year,4,INK,PAPER); text(54,12,u"/",MUTED,PAPER);
        number(66,12,t.month,2,INK,PAPER); text(86,12,u"/",MUTED,PAPER);
        number(98,12,t.day,2,INK,PAPER); text(130,12,weekday,MUTED,PAPER);
    }
    if (full) {
        text(210,12,u"闹钟",TEAL,PAPER);
        if (alarm.enabled) {
            number(250,12,alarm.hour,2,TEAL,PAPER); text(270,12,u":",TEAL,PAPER);
            number(280,12,alarm.minute,2,TEAL,PAPER);
        } else text(250,12,u"关",MUTED,PAPER);
        LCD_FillRect(14,40,292,1,LINE);
        LCD_FillRect(14,155,292,1,LINE);
        if (!calibrated) text(16,42,u"请校准时间",TEAL,PAPER);
        climate(); footer();
    }
    if (full || t.hour!=prev.hour || t.minute!=prev.minute) large_time(t.hour,t.minute);
    number(261,115,t.second,2,INK,PAPER); text(285,115,u"秒",MUTED,PAPER);
    shown_counter=value;
}

static void render(void)
{
    LCD_Clear(PAPER);
    if (page==HOME) { render_home(true); return; }
    bool clock=page==SET_TIME;
    text(16,11,clock?u"校准时间":u"每日闹钟",TEAL,PAPER);
    text(150,11,u"10 秒无操作取消",MUTED,PAPER);
    LCD_FillRect(14,40,292,1,LINE);
    large_time(clock?draft.hour:edit_alarm.hour,clock?draft.minute:edit_alarm.minute);
    if ((clock && field<2) || (!clock && (field==1 || field==2))) {
        bool hour=field==(clock?0u:1u);
        LCD_FillRect(hour?16:145,143,98,4,TEAL);
        text(260,110,hour?u"小时":u"分钟",TEAL,PAPER);
    }
    if (clock) {
        unsigned xs[]={16,125,215}, values[]={draft.year,draft.month,draft.day};
        const uint16_t *labels[]={u"年",u"月",u"日"};
        for (unsigned i=0;i<3;++i) {
            bool selected=field==i+2;
            uint16_t bg=selected?TEAL:PAPER, fg=selected?WHITE:INK;
            unsigned digits=i==0?4:2;
            LCD_FillRect(xs[i],165,i==0?84:68,30,bg);
            number(xs[i]+6,171,values[i],digits,fg,bg);
            text(xs[i]+9+digits*10,171,labels[i],fg,bg);
        }
    } else {
        for (unsigned i=0;i<2;++i) {
            unsigned x=i?164:16;
            bool selected=field==(i?3u:0u);
            uint16_t bg=selected?TEAL:PAPER, fg=selected?WHITE:INK;
            LCD_FillRect(x,165,140,30,bg);
            text(x+6,171,i?u"整点提示":u"闹钟",fg,bg);
            text(x+90,171,(i?edit_alarm.chime:edit_alarm.enabled)?u"开":u"关",fg,bg);
        }
    }
    footer();
}

static unsigned step(unsigned value,unsigned min,unsigned max,bool up)
{
    if (up) return value>=max?min:value+1;
    return value<=min?max:value-1;
}

static bool screen_off, aligning, repeat_touch;
static unsigned target;

static void show_target(bool retry)
{
    TouchPoint t=touch_targets[target];
    LCD_Clear(PAPER);
    text(retry?96:117,92,retry?u"校准失败，请再按":u"请按 + 校准",INK,PAPER);
    number(145,122,target+1,1,TEAL,PAPER);
    text(155,122,u"/4",TEAL,PAPER);
    LCD_FillRect(t.x-12,t.y-1,25,3,TEAL);
    LCD_FillRect(t.x-1,t.y-12,3,25,TEAL);
    last_input=HAL_GetTick();
}

static unsigned input_digits, input_value;

bool ClockUI_CanAdjust(void)
{
    return page!=HOME && !screen_off && sound!=RING;
}

static void enter_digit(unsigned digit)
{
    bool clock=page==SET_TIME;
    if (!clock && (field==0 || field==3)) return;
    unsigned *value, min=0, max, digits=2;
    if (clock && field==2) { value=&draft.year; min=2000; max=2099; digits=4; }
    else if (clock && field==3) { value=&draft.month; min=1; max=12; }
    else if (clock && field==4) { value=&draft.day; min=1; max=month_days(draft.year,draft.month); }
    else if (field==(clock?0u:1u)) { value=clock?&draft.hour:&edit_alarm.hour; max=23; }
    else { value=clock?&draft.minute:&edit_alarm.minute; max=59; }
    input_value=(input_digits?input_value*10:0)+digit;
    if (++input_digits<digits) {
        number(250,42,input_value,input_digits,TEAL,PAPER);
        return;
    }
    input_digits=0;
    if (input_value>=min && input_value<=max) {
        *value=input_value;
        if (clock && draft.day>month_days(draft.year,draft.month))
            draft.day=month_days(draft.year,draft.month);
        render();
    } else {
        render();
        number(200,42,min,digits,MUTED,PAPER);
        text(200+10*digits,42,u"-",MUTED,PAPER);
        number(210+10*digits,42,max,digits,MUTED,PAPER);
    }
}

void ClockUI_Key(ClockKey key)
{
    repeat_touch=false;
    last_input=HAL_GetTick();
    if (aligning) {
        aligning=false;
        render();
        return;
    }
    if (sound==RING) {
        input_digits=0;
        start_sound(QUIET);
        footer();
        return;
    }
    if (key<CLOCK_0) input_digits=0;
    if (key==CLOCK_POWER) {
        page=HOME;
        screen_off=!screen_off;
        if (!screen_off) render();
        LCD_SetDisplay(!screen_off);
        return;
    }
    if (screen_off && key!=CLOCK_MUTE) return;
    if (key>=CLOCK_0 && key<=CLOCK_9) {
        if (page!=HOME) enter_digit(key-CLOCK_0);
        return;
    }
    if (key==CLOCK_MUTE || (page==HOME && key==CLOCK_MINUS)) {
        key_muted=!key_muted;
        BKP->DR3=key_muted;
        if (sound==CLICK) start_sound(QUIET);
        if (!key_muted && sound==QUIET) start_sound(CLICK);
        footer();
        return;
    }
    if (page==HOME && key!=CLOCK_MODE) return;
    if (!key_muted && sound!=CHIME) start_sound(CLICK);
    if (key==CLOCK_MODE) {
        if (page==HOME) {
            page=SET_TIME; original=draft=decode(counter());
        } else if (page==SET_TIME) {
            if (!save_time()) { text(180,42,u"保存失败",TEAL,PAPER); return; }
            page=SET_ALARM; edit_alarm=alarm;
        } else {
            alarm=edit_alarm;
            BKP->DR2=0x8000 | (alarm.chime<<12) | (alarm.enabled<<11) |
                     (alarm.hour<<6) | alarm.minute;
            page=HOME;
        }
        field=0;
    } else if (page==HOME) return;
    else if (key==CLOCK_NEXT) field=(field+1)%(page==SET_TIME?5:4);
    else {
        bool up=key==CLOCK_PLUS;
        if (page==SET_TIME) {
            switch (field) {
            case 0: draft.hour=step(draft.hour,0,23,up); break;
            case 1: draft.minute=step(draft.minute,0,59,up); break;
            case 2: draft.year=step(draft.year,2000,2099,up); break;
            case 3: draft.month=step(draft.month,1,12,up); break;
            case 4: draft.day=step(draft.day,1,month_days(draft.year,draft.month),up); break;
            }
            unsigned limit=month_days(draft.year,draft.month);
            if (draft.day>limit) draft.day=limit;
        } else {
            switch (field) {
            case 0: edit_alarm.enabled=up; break;
            case 1: edit_alarm.hour=step(edit_alarm.hour,0,23,up); break;
            case 2: edit_alarm.minute=step(edit_alarm.minute,0,59,up); break;
            case 3: edit_alarm.chime=up; break;
            }
        }
    }
    render();
}

static void poll_touch(uint32_t now)
{
    static TouchPoint samples[4];
    static bool awaiting_position;
    static ClockKey held;
    static uint32_t repeat_at;
    TouchPoint raw,p;
    TouchEvent event=Touch_Poll(&raw);
    if (event==TOUCH_NONE) return;
    if (event==TOUCH_HOLD && !awaiting_position) {
        if (!repeat_touch) return;
        if (!ClockUI_CanAdjust() || !Touch_Map(raw,&p) || p.y<FOOT_Y ||
            p.x/BUTTON_W!=(int)held) {
            repeat_touch=false;
        } else if ((int32_t)(now-repeat_at)>=0) {
            ClockUI_Key(held);
            repeat_touch=true;
            repeat_at=now+120;
        }
        return;
    }
    awaiting_position=false;
    repeat_touch=false;
    if (sound==RING || screen_off) {
        ClockUI_Key(CLOCK_POWER); /* Acknowledge a ring before waking. */
        return;
    }
    if (aligning) {
        samples[target++]=raw;
        if (target<4) show_target(false);
        else if (Touch_Calibrate(samples)) { aligning=false; render(); }
        else { target=0; show_target(true); }
        return;
    }
    if (!Touch_Map(raw,&p)) {
        if (Touch_IsCalibrated()) {
            /* Retry a noisy first coordinate without requiring a new tap. */
            awaiting_position=true;
        } else if (page==HOME) {
            aligning=true;
            target=0;
            show_target(false);
        }
        return;
    }
    if (page==HOME) {
        if (p.y>=FOOT_Y && p.x>=200) ClockUI_Key(CLOCK_MUTE);
        else if (p.y>=FOOT_Y ? p.x>=100 : (p.y<41 && p.x>=200)) {
            page=SET_ALARM;
            edit_alarm=alarm;
            field=0;
            input_digits=0;
            last_input=now;
            if (!key_muted && sound==QUIET) start_sound(CLICK);
            render();
        } else if (p.y>=FOOT_Y || p.y<156) ClockUI_Key(CLOCK_MODE);
        return;
    }
    if (p.y>=FOOT_Y) {
        held=(ClockKey)(p.x/BUTTON_W);
        ClockUI_Key(held);
        repeat_touch=(held==CLOCK_PLUS || held==CLOCK_MINUS) &&
                     (page==SET_TIME || field==1 || field==2);
        repeat_at=now+500;
        return;
    }
    if (p.y<41) return;
    if (p.y<156) {
        if (p.x>=250) return;
        field=(page==SET_TIME?0u:1u)+(p.x>=129);
    } else if (page==SET_TIME) {
        field=p.x<112?2:p.x<204?3:4;
    } else {
        field=p.x<160?0:3;
        bool enabled=field==0?edit_alarm.enabled:edit_alarm.chime;
        ClockUI_Key(enabled?CLOCK_MINUS:CLOCK_PLUS);
        return;
    }
    last_input=now;
    input_digits=0;
    if (!key_muted && sound==QUIET) start_sound(CLICK);
    render();
}

void ClockUI_Environment(bool valid,int8_t celsius,uint8_t rh)
{
    valid=valid && rh<=100;
    if (env_valid==valid && (!valid || (temperature==celsius && humidity==rh))) return;
    env_valid=valid; temperature=celsius; humidity=rh;
    if (!aligning && page==HOME) climate();
}

void ClockUI_Init(void)
{
    calibrated=BKP->DR1==0xc108;
    checked_minute=counter()/60u;
    key_muted=BKP->DR3==1;
    uint16_t saved=BKP->DR2;
    alarm=(Alarm){7,0,false,false};
    if ((saved&0x8000) && ((saved>>6)&31)<24 && (saved&63)<60)
        alarm=(Alarm){(saved>>6)&31,saved&63,(saved>>11)&1,(saved>>12)&1};
    Touch_Init();
    aligning=!Touch_IsCalibrated() || HAL_GPIO_ReadPin(GPIOC,KEY1_MODE_Pin)==GPIO_PIN_RESET;
    if (aligning) show_target(false);
    else render();
}

void ClockUI_Poll(void)
{
    static const uint16_t pins[]={KEY1_MODE_Pin,KEY2_NEXT_Pin,KEY3_PLUS_Pin,KEY4_MINUS_Pin};
    static struct { bool raw,held,allow_repeat; uint32_t changed,repeat; } keys[4];
    uint32_t now=HAL_GetTick();
    uint32_t minute=counter()/60u;
    bool was_ringing=sound==RING;
    update_sound();
    if (minute!=checked_minute) {
        checked_minute=minute;
        if (calibrated && alarm.enabled && minute%1440==alarm.hour*60+alarm.minute &&
            minute!=last_alarm_minute) {
            last_alarm_minute=minute;
            start_sound(RING);
        } else if (calibrated && alarm.chime && minute%60==0 && sound!=RING) {
            start_sound(CHIME);
        }
    }
    if (aligning && (sound==RING || now-last_input>=20000u)) {
        aligning=false;
        render();
    }
    if (was_ringing!=(sound==RING)) { repeat_touch=false; footer(); }
    poll_touch(now);
    static bool wait_mode_release=true;
    for (unsigned i=0;i<4;++i) {
        bool down=HAL_GPIO_ReadPin(GPIOC,pins[i])==GPIO_PIN_RESET;
        if (i==0 && wait_mode_release) {
            if (down) continue;
            wait_mode_release=false;
        }
        if (down!=keys[i].raw) { keys[i].raw=down; keys[i].changed=now; }
        if (now-keys[i].changed>=20 && keys[i].held!=down) {
            keys[i].held=down;
            if (down) {
                keys[i].allow_repeat=i>=2 && page!=HOME && sound!=RING;
                ClockUI_Key((ClockKey)i); keys[i].repeat=now+500;
            }
        } else if (down && keys[i].held && keys[i].allow_repeat && page!=HOME &&
                   sound!=RING && (int32_t)(now-keys[i].repeat)>=0) {
            ClockUI_Key((ClockKey)i); keys[i].repeat=now+120;
        }
    }
    if (aligning) return;
    if (page!=HOME && now-last_input>=10000u && (int32_t)(now-last_input)>=0) {
        page=HOME; render();
    } else if (page==HOME && shown_counter!=counter()) render_home(false);
}
