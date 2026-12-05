#ifndef ELECTRONIC_CLOCK_LCD_H
#define ELECTRONIC_CLOCK_LCD_H

#include <stdbool.h>
#include <stdint.h>

#define LCD_WIDTH  320u
#define LCD_HEIGHT 240u

/* Call after MX_GPIO_Init and MX_FSMC_Init. Clears to black and enables display. */
void LCD_Init(void);
/* Switch panel output and backlight together; GRAM contents are retained. */
void LCD_SetDisplay(bool enabled);

/* Landscape coordinates, origin at top left. Colors are native RGB565 words. */
void LCD_Clear(uint16_t color);
void LCD_DrawPixel(uint16_t x, uint16_t y, uint16_t color);
void LCD_FillRect(uint16_t x, uint16_t y, uint16_t width, uint16_t height,
                  uint16_t color);
/* Source is width x height, row-major. Right and bottom edges are clipped. */
void LCD_DrawBitmap(uint16_t x, uint16_t y, uint16_t width, uint16_t height,
                    const uint16_t *pixels);

#endif
