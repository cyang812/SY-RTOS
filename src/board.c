#include "stm32f7xx.h"
#include "board.h"
#include "os_config.h"

#define SHIELD_RGB_PINS_A ((1U << 15) | (1U << 8))
#define SHIELD_RGB_PIN_B  (1U << 15)

static volatile uint32_t debug_led3_on;
static volatile uint32_t debug_led2_on;
static volatile uint32_t debug_rgb_on;

void board_init(void)
{
    SCB_DisableICache();
    /* Do not clean cache RAM that has not been initialized after reset. */
    if ((SCB->CCR & SCB_CCR_DC_Msk) != 0U) {
        SCB_DisableDCache();
    }
#if OS_ENABLE_FPU
    SCB->CPACR |= (0xFU << 20);
    FPU->FPCCR |= FPU_FPCCR_ASPEN_Msk | FPU_FPCCR_LSPEN_Msk;
#else
    SCB->CPACR &= ~(0xFU << 20);
    FPU->FPCCR &= ~(FPU_FPCCR_ASPEN_Msk | FPU_FPCCR_LSPEN_Msk);
#endif
    __DSB();
    __ISB();

    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_GPIOBEN | RCC_AHB1ENR_GPIOIEN;
    (void)RCC->AHB1ENR;
    /* RGB LED5: D9/PA15, D10/PA8, D11/PB15; common cathode, active high. */
    GPIOA->BSRR = SHIELD_RGB_PINS_A << 16;
    GPIOA->MODER = (GPIOA->MODER & ~((3U << 30) | (3U << 16))) |
                   (1U << 30) | (1U << 16);
    GPIOA->OTYPER &= ~SHIELD_RGB_PINS_A;
    GPIOA->OSPEEDR &= ~((3U << 30) | (3U << 16));
    GPIOA->PUPDR &= ~((3U << 30) | (3U << 16));

    /* Shield LED2 is D12/PB14; LED3 shares D13/PI1 with onboard LD1. */
    GPIOB->BSRR = ((1U << 14) | SHIELD_RGB_PIN_B) << 16;
    GPIOB->MODER = (GPIOB->MODER & ~((3U << 28) | (3U << 30))) |
                   (1U << 28) | (1U << 30);
    GPIOB->OTYPER &= ~((1U << 14) | SHIELD_RGB_PIN_B);
    GPIOB->OSPEEDR &= ~((3U << 28) | (3U << 30));
    GPIOB->PUPDR &= ~((3U << 28) | (3U << 30));

    GPIOI->BSRR = 1U << 17;
    GPIOI->MODER = (GPIOI->MODER & ~(3U << 2)) | (1U << 2);
    GPIOI->OTYPER &= ~(1U << 1);
    GPIOI->OSPEEDR &= ~(3U << 2);
    GPIOI->PUPDR &= ~(3U << 2);

    debug_led3_on = 0U;
    debug_led2_on = 0U;
    debug_rgb_on = 0U;
}

void board_shield_led3_toggle(void)
{
    GPIOI->ODR ^= 1U << 1;
    debug_led3_on = (GPIOI->ODR >> 1) & 1U;
}

void board_shield_led2_toggle(void)
{
    const uint32_t pin = 1U << 14;
    const uint32_t on = (GPIOB->ODR & pin) == 0U ? 1U : 0U;
    /* RGB shares GPIOB; do not write back a stale value for its PB15 pin. */
    GPIOB->BSRR = on != 0U ? pin : (pin << 16);
    debug_led2_on = on;
}

void board_shield_rgb_cycle(void)
{
    static uint32_t channel = 0U;

    /* Clear both ports first so a transition does not briefly mix colors. */
    GPIOA->BSRR = SHIELD_RGB_PINS_A << 16;
    GPIOB->BSRR = SHIELD_RGB_PIN_B << 16;
    if (channel == 0U) {
        GPIOA->BSRR = 1U << 15;
    } else if (channel == 1U) {
        GPIOA->BSRR = 1U << 8;
    } else {
        GPIOB->BSRR = SHIELD_RGB_PIN_B;
    }
    if (++channel == 3U) {
        channel = 0U;
    }

    debug_rgb_on = !debug_rgb_on;
}
