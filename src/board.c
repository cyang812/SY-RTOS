#include "stm32f7xx.h"
#include "board.h"
#include "os.h"

void board_init(void)
{
    SCB_DisableICache();
    SCB_DisableDCache();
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

    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOIEN;
    (void)RCC->AHB1ENR;
    GPIOI->BSRR = 1U << 17;
    GPIOI->MODER = (GPIOI->MODER & ~(3U << 2)) | (1U << 2);
    GPIOI->OTYPER &= ~(1U << 1);
    GPIOI->OSPEEDR &= ~(3U << 2);
    GPIOI->PUPDR &= ~(3U << 2);
}

void board_led_toggle(void)
{
    GPIOI->ODR ^= 1U << 1;
}
