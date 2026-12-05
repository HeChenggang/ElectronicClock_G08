#include "dht11.h"
#include "clock_ui.h"
#include "tim.h"

enum { SAMPLE_INTERVAL_MS = 2100, START_LOW_MS = 20, EDGE_TIMEOUT_US = 120 };
static uint32_t phase_start;
static bool starting;

/* PE6 is open drain. Writing one releases the bus; IDR reads its actual level. */
static bool wait_edge(bool current_high, uint16_t *duration)
{
    uint16_t start = (uint16_t)TIM2->CNT;
    do {
        *duration = (uint16_t)((uint16_t)TIM2->CNT - start);
        if (*duration >= EDGE_TIMEOUT_US) return false;
    } while (((DHT11_GPIO_Port->IDR & DHT11_Pin) != 0) == current_high);
    return true;
}

static bool read_frame(uint8_t data[5])
{
    uint16_t us;
    HAL_GPIO_WritePin(DHT11_GPIO_Port, DHT11_Pin, GPIO_PIN_SET);
    /* First allow the pull-up to raise the line, then await the sensor response. */
    if (!wait_edge(false, &us) || !wait_edge(true, &us) ||
        !wait_edge(false, &us) || us < 45 || !wait_edge(true, &us) || us < 45)
        return false;

    for (unsigned bit = 0; bit < 40; ++bit) {
        if (!wait_edge(false, &us) || !wait_edge(true, &us) || us < 10)
            return false;
        unsigned index = bit / 8;
        data[index] = (uint8_t)((data[index] << 1) | (us > 48));
    }
    return data[4] == (uint8_t)(data[0] + data[1] + data[2] + data[3]) &&
           data[0] <= 100 && data[2] <= 50;
}

void DHT11_Init(void)
{
    if (HAL_TIM_Base_Start(&htim2) != HAL_OK) Error_Handler();
    phase_start = HAL_GetTick();
}

void DHT11_Poll(void)
{
    static unsigned failures;
    uint32_t now = HAL_GetTick();
    if (!starting) {
        if (now - phase_start < SAMPLE_INTERVAL_MS) return;
        HAL_GPIO_WritePin(DHT11_GPIO_Port, DHT11_Pin, GPIO_PIN_RESET);
        phase_start = now;
        starting = true;
        return;
    }
    if (now - phase_start < START_LOW_MS) return;
    starting = false;
    uint8_t data[5] = {0};
    if (read_frame(data)) {
        failures = 0;
        ClockUI_Environment(true, (int8_t)data[2], data[0]);
    } else if (failures < 2 && ++failures == 2) {
        ClockUI_Environment(false, 0, 0);
    }
    phase_start = HAL_GetTick();
}
