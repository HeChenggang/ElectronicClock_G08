#include "lcd.h"
#include "main.h"

/* NE1 selects bank 1. On a 16-bit bus, external A16 is CPU address bit 17. */
#define LCD_COMMAND (*(volatile uint16_t *)0x60000000u)
#define LCD_DATA    (*(volatile uint16_t *)0x60020000u)

enum {
    SLEEP_OUT = 0x11, DISPLAY_OFF = 0x28, DISPLAY_ON = 0x29,
    COLUMN_ADDRESS = 0x2A, PAGE_ADDRESS = 0x2B, MEMORY_WRITE = 0x2C
};

static void set_range(uint8_t command, uint16_t first, uint16_t last)
{
    LCD_COMMAND = command;
    LCD_DATA = first >> 8;
    LCD_DATA = first & 0xffu;
    LCD_DATA = last >> 8;
    LCD_DATA = last & 0xffu;
}

static bool begin_rect(uint16_t x, uint16_t y, uint16_t *width, uint16_t *height)
{
    if (x >= LCD_WIDTH || y >= LCD_HEIGHT || !*width || !*height)
        return false;
    if (*width > LCD_WIDTH - x)
        *width = LCD_WIDTH - x;
    if (*height > LCD_HEIGHT - y)
        *height = LCD_HEIGHT - y;

    set_range(COLUMN_ADDRESS, x, x + *width - 1u);
    set_range(PAGE_ADDRESS, y, y + *height - 1u);
    LCD_COMMAND = MEMORY_WRITE;
    return true;
}

void LCD_SetDisplay(bool enabled)
{
    if (enabled) {
        LCD_COMMAND = DISPLAY_ON;
        HAL_GPIO_WritePin(LCD_BL_GPIO_Port, LCD_BL_Pin, GPIO_PIN_RESET);
    } else {
        HAL_GPIO_WritePin(LCD_BL_GPIO_Port, LCD_BL_Pin, GPIO_PIN_SET);
        LCD_COMMAND = DISPLAY_OFF;
    }
}

void LCD_Init(void)
{
    static const struct {
        uint8_t command, count, data[15];
    } setup[] = {
        {0xCF, 3, {0x00, 0x81, 0x30}},             /* Power control B */
        {0xED, 4, {0x64, 0x03, 0x12, 0x81}},       /* Power-on sequence */
        {0xE8, 3, {0x85, 0x10, 0x78}},             /* Driver timing A */
        {0xCB, 5, {0x39, 0x2C, 0x00, 0x34, 0x02}}, /* Power control A */
        {0xF7, 1, {0x20}}, {0xEA, 2, {0x00, 0x00}},
        /* EmbedFire Zhinanzhe panel settings for controller ID 0x9341. */
        {0xB1, 2, {0x00, 0x1B}},                   /* Frame rate */
        {0xB6, 2, {0x0A, 0xA2}},                   /* Panel scan configuration */
        {0xC0, 1, {0x35}}, {0xC1, 1, {0x11}},
        {0xC5, 2, {0x45, 0x45}}, {0xC7, 1, {0xA2}}, /* VCOM */
        {0xF2, 1, {0x00}}, {0x26, 1, {0x01}},
        {0xE0, 15, {0x0F,0x26,0x24,0x0B,0x0E,0x09,0x54,0xA8,
                    0x46,0x0C,0x17,0x09,0x0F,0x07,0x00}},
        {0xE1, 15, {0x00,0x19,0x1B,0x04,0x10,0x07,0x2A,0x47,
                    0x39,0x03,0x06,0x06,0x30,0x38,0x0F}},
        {0x36, 1, {0x68}},                         /* Landscape: MX | MV | BGR (scan mode 3) */
        {0x3A, 1, {0x55}}                          /* 16-bit RGB565 */
    };

    HAL_GPIO_WritePin(LCD_BL_GPIO_Port, LCD_BL_Pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(LCD_RST_GPIO_Port, LCD_RST_Pin, GPIO_PIN_RESET);
    HAL_Delay(20);
    HAL_GPIO_WritePin(LCD_RST_GPIO_Port, LCD_RST_Pin, GPIO_PIN_SET);
    HAL_Delay(120);
    for (unsigned i = 0; i < sizeof(setup) / sizeof(setup[0]); ++i) {
        LCD_COMMAND = setup[i].command;
        for (unsigned j = 0; j < setup[i].count; ++j)
            LCD_DATA = setup[i].data[j];
    }
    LCD_COMMAND = SLEEP_OUT;
    HAL_Delay(120);
    LCD_Clear(0);
    LCD_SetDisplay(true);
}

void LCD_FillRect(uint16_t x, uint16_t y, uint16_t width, uint16_t height,
                  uint16_t color)
{
    if (!begin_rect(x, y, &width, &height))
        return;
    uint32_t count = (uint32_t)width * height;
    while (count--)
        LCD_DATA = color;
}

void LCD_Clear(uint16_t color)
{
    LCD_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, color);
}

void LCD_DrawPixel(uint16_t x, uint16_t y, uint16_t color)
{
    LCD_FillRect(x, y, 1, 1, color);
}

void LCD_DrawBitmap(uint16_t x, uint16_t y, uint16_t width, uint16_t height,
                    const uint16_t *pixels)
{
    const uint16_t stride = width;
    if (!pixels || !begin_rect(x, y, &width, &height))
        return;
    for (uint16_t row = 0; row < height; ++row) {
        for (uint16_t col = 0; col < width; ++col)
            LCD_DATA = pixels[col];
        pixels += stride;
    }
}
