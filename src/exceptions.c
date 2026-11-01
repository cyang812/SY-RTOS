#include "os.h"

void NMI_Handler(void);
void HardFault_Handler(void);
void MemManage_Handler(void);
void BusFault_Handler(void);
void UsageFault_Handler(void);
void SysTick_Handler(void);

void NMI_Handler(void)
{
    os_panic(OS_FAULT_EXCEPTION);
}

void HardFault_Handler(void)
{
    os_panic(OS_FAULT_EXCEPTION);
}

void MemManage_Handler(void)
{
    os_panic(OS_FAULT_EXCEPTION);
}

void BusFault_Handler(void)
{
    os_panic(OS_FAULT_EXCEPTION);
}

void UsageFault_Handler(void)
{
    os_panic(OS_FAULT_EXCEPTION);
}

void SysTick_Handler(void)
{
    os_panic(OS_FAULT_EXCEPTION);
}
