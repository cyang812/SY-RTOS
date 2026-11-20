#include <stdint.h>
#include "stm32f7xx.h"
#include "board.h"
#include "os.h"

#define EVENT_A (1U << 0)
#define EVENT_B (1U << 1)

int main(void);
void TIM2_IRQHandler(void);

static OsEventFlags events = OS_EVENT_FLAGS_INITIALIZER(0U);
static OsSemaphore pulses = OS_SEMAPHORE_INITIALIZER(0U, 1U);
static volatile uint32_t any_bits;
static volatile uint32_t all_bits;
static volatile OsResult demo_error = OS_SUCCESS;

static void check_result(OsResult result)
{
    if (result != OS_SUCCESS) {
        demo_error = result;
        for (;;) {
            os_delay_ms(1000U);
        }
    }
}

static void start_timer(void)
{
    /* This experiment uses the existing reset clock: HSI/HCLK/APB1 = 16 MHz. */
    if (SystemCoreClock != 16000000U || (RCC->CFGR & RCC_CFGR_PPRE1) != 0U) {
        check_result(OS_INVALID);
    }
    RCC->APB1ENR |= RCC_APB1ENR_TIM2EN;
    (void)RCC->APB1ENR;
    RCC->APB1RSTR |= RCC_APB1RSTR_TIM2RST;
    RCC->APB1RSTR &= ~RCC_APB1RSTR_TIM2RST;
    TIM2->PSC = 16000U - 1U;
    TIM2->ARR = 250U - 1U;
    /* Load the prescaler without producing a demo pulse. */
    TIM2->CR1 = TIM_CR1_URS;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->SR = 0U;
    NVIC_ClearPendingIRQ(TIM2_IRQn);
    NVIC_SetPriority(TIM2_IRQn, (1U << __NVIC_PRIO_BITS) - 2U);
    TIM2->DIER = TIM_DIER_UIE;
    NVIC_EnableIRQ(TIM2_IRQn);
    TIM2->CR1 = TIM_CR1_URS | TIM_CR1_CEN;
}

void TIM2_IRQHandler(void)
{
    static bool send_b;
    if ((TIM2->SR & TIM_SR_UIF) != 0U) {
        TIM2->SR = ~TIM_SR_UIF;
        const uint32_t mask = send_b ? EVENT_A | EVENT_B : EVENT_A;
        send_b = !send_b;
        OsResult result = os_event_set_from_isr(&events, mask);
        if (result == OS_SUCCESS) {
            result = os_semaphore_give_from_isr(&pulses);
        }
        if (result != OS_SUCCESS) {
            demo_error = result;
            TIM2->DIER = 0U;
            TIM2->CR1 = 0U;
        }
    }
    __DSB();
}

static void any_task(void *argument)
{
    (void)argument;
    for (;;) {
        uint32_t matched;
        check_result(os_event_wait(&events, EVENT_A | EVENT_B, OS_EVENT_ANY,
                                   true, 700U, &matched));
        any_bits = matched;
        board_shield_led2_toggle();
    }
}

static void all_task(void *argument)
{
    (void)argument;
    for (;;) {
        uint32_t matched;
        check_result(os_event_wait(&events, EVENT_A | EVENT_B, OS_EVENT_ALL,
                                   true, 700U, &matched));
        all_bits = matched;
        board_shield_rgb_cycle();
    }
}

static void pulse_task(void *argument)
{
    (void)argument;
    start_timer();
    for (;;) {
        check_result(os_semaphore_take(&pulses, OS_WAIT_FOREVER));
        board_shield_led3_toggle();
    }
}

int main(void)
{
    board_init();
    os_init();
    if (!os_create_task(any_task, "any", NULL, 0U) ||
        !os_create_task(all_task, "all", NULL, 1U) ||
        !os_create_task(pulse_task, "pulse", NULL, 2U)) {
        return 1;
    }
    os_start();
}
