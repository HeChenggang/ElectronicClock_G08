#ifndef DHT11_H
#define DHT11_H

/* Call after GPIO and the 1 MHz TIM2 timebase have been initialized. */
void DHT11_Init(void);
void DHT11_Poll(void);

#endif
