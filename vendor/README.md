# Vendored support (not the kernel)

These are small, **unmodified** subsets of official upstream sources.
No network access or CubeMX generation is needed to build the IAR project.
Each component's license is included in its directory, and the source
copyright notices are retained.
The targeted `.gitattributes` rules also preserve these upstream files'
bytes when Windows Git line-ending conversion is enabled.

| Component | Pinned source | Files |
|---|---|---|
| ST STM32F7 CMSIS device support | `STMicroelectronics/cmsis-device-f7`, tag `v1.2.10`, commit `2352e888e821aa0f4fe549bd5ea81d29c67a3222` | `stm32f7xx.h`, `stm32f746xx.h`, `system_stm32f7xx.h`, vendor system initialization, IAR STM32F746 startup/vector table, `LICENSE.md` |
| Arm CMSIS Core | `ARM-software/CMSIS_5`, tag `5.9.0`, commit `61e36449f53c25ef7825c40f7dd93685736f457f` | Cortex-M7, IAR compiler support, version, cache and MPU register-access headers, `LICENSE.txt` |

ST's original source locations are `Include`, `Source/Templates`, and
`Source/Templates/iar`. The two source files here are flattened into
`stm32f7\Source`; their contents are unchanged. CMSIS headers come from
`CMSIS/Core/Include`.

The vendor weak SVC/PendSV/SysTick handlers are superseded by our strong
definitions; unhandled fault handlers retain their vendor defaults.
The vendor reset handler and IAR runtime still own reset, vector scaffolding,
and C initialization.

`USER_VECT_TAB_ADDRESS` and `VECT_TAB_OFFSET=0x0` select internal flash
at `0x08000000`. `FPU=None` keeps the vendor `SystemInit` FPU-enabling
branch out of the compiled image. No `DATA_IN_ExtSDRAM` or
`DATA_IN_ExtSRAM` configuration is used.

LED wiring was checked against ST's
[`32f746gdiscovery-bsp`](https://github.com/STMicroelectronics/32f746gdiscovery-bsp):
the green user LED is **PI1**, active high. We use only CMSIS register
definitions to configure it; the BSP and HAL are not linked.
