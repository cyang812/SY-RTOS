#include "stm32f7xx.h"
#include "board.h"
#include "os.h"

void board_init(void)
{
    SCB_DisableICache();
    /* Do not clean cache RAM that has not been initialized after reset. */
    if ((SCB->CCR & SCB_CCR_DC_Msk) != 0U) {
        SCB_DisableDCache();
    }
    SCB->CPACR &= ~(0xFU << 20);
    FPU->FPCCR &= ~(FPU_FPCCR_ASPEN_Msk | FPU_FPCCR_LSPEN_Msk);
    __DSB();
    __ISB();

    if ((RCC->CFGR & RCC_CFGR_SWS) != 0U ||
        (RCC->CR & RCC_CR_HSIRDY) == 0U ||
        (SCB->CCR & (SCB_CCR_IC_Msk | SCB_CCR_DC_Msk)) != 0U ||
        (SCB->CPACR & (0xFU << 20)) != 0U) {
        os_panic(OS_FAULT_BOARD);
    }

    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOBEN | RCC_AHB1ENR_GPIOIEN;
    (void)RCC->AHB1ENR;
    /* Shield LED2 is D12/PB14; LED3 shares D13/PI1 with onboard LD1. */
    GPIOB->BSRR = 1U << 30;
    GPIOB->MODER = (GPIOB->MODER & ~(3U << 28)) | (1U << 28);
    GPIOB->OTYPER &= ~(1U << 14);
    GPIOB->OSPEEDR &= ~(3U << 28);
    GPIOB->PUPDR &= ~(3U << 28);

    GPIOI->BSRR = 1U << 17;
    GPIOI->MODER = (GPIOI->MODER & ~(3U << 2)) | (1U << 2);
    GPIOI->OTYPER &= ~(1U << 1);
    GPIOI->OSPEEDR &= ~(3U << 2);
    GPIOI->PUPDR &= ~(3U << 2);
}

void board_shield_led3_toggle(void)
{
    GPIOI->ODR ^= 1U << 1;
}

void board_shield_led2_toggle(void)
{
    GPIOB->ODR ^= 1U << 14;
}
