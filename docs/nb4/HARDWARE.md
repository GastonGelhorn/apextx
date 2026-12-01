# Original Noble NB4 hardware

The target uses an STM32F429 with 2 MiB internal flash, external SDRAM, a
320 x 480 display, and an 8 MiB GD25Q64 SPI NOR device.

| Function | Hardware route |
|---|---|
| Steering / throttle ADC | PA2 channel 2 / PA3 channel 3 |
| Auxiliary ADC | PC2 channel 12 / PA7 channel 7 |
| Battery ADC | PC5 channel 15 |
| Touch controller | FT6236, PB7/PB8, interrupt PB9, reset PB12 |
| SPI NOR | SPI6, PG13/PG14/PG12, chip select PG6 |
| Power button / hold | PI11 active low / PI14 |
| AFHDS3 UART | USART6, PC6 TX, PC7 RX, AF8, 1.5 Mbaud 8N1 |
| AFHDS3 power | enabled PD11=1, PI8=1; disabled PD11=0, PI8=1 |
| Mini-Z grip module UART | USART3, PB10 TX, PB11 RX, AF7, 1.5 Mbaud 8N1 |
| Mini-Z grip module power | enabled PD11=0, PI8=0; disabled PD11=0, PI8=1 |
| Haptic motor | PA8, TIM1 channel 1 |
| Addressable LED | PH12, TIM5 channel 3, four WS2812 pixels |

The display backlight keeps the original 10 kHz PWM and the normal electrical
drive. Its 0-100 user scale maps to timer counts 0-99, so level 100 is now a
true 100% duty cycle instead of 100/101. This increases the attainable maximum
slightly without overdriving the backlight.

The UI, display refresh and touch polling use a common 20 ms cadence. Touch
interrupts are timestamped before deferred I2C handling; transient bus errors
preserve the last valid state and retry with bounded backoff. The framebuffer
path tracks the changed horizontal extent of each physical row, so separated
small invalidations no longer force a near-full 320 x 480 copy.

The AFHDS3 framing is addressless SLIP with a complement checksum. The selected
route and electrical sequence are recorded in `rf/qualification.json`.

The FS-RM005 Mini-Z FHSS module in the grip slot speaks the same framing. The
two modules are never powered together: PD11 goes low before PI8 does. The
grip module keeps repeating the last channel frame it received, so stopping RF
always removes its power instead of only stopping the frames. Five consecutive
unanswered status polls or a reply outside run mode while driving cut power.
The radio waits before restarting the module and resumes channel output after
completing the ready, standby and run handshake. Only the ready,
state, mode, bind, channel and version commands may be sent to it; anything
else, module updates in particular, is dropped in the transport. This route has
been tested on an NB4+ with a Mini-Z MR-04 RWD, not on an original NB4.

## SPI NOR layout

The custom firmware uses the complete GD25Q64 for its filesystem. Archive the
original unit-specific factory calibration, stock configuration, internal MCU
flash, option bytes, and OTP snapshot in a private location before reclaiming
the original NOR region. Device backups must not be committed to this
repository.

| Address range | Purpose |
|---|---|
| `0x000000-0x7FFFFF` | EdgeTX FrFTL and FAT filesystem, 8 MiB physical |

FrFTL reserves pages for translation tables and wear management, leaving
7.875 MiB of logical storage. The filesystem uses 512-byte clusters. One
size-bounded ApexTX voice pack in one language can coexist with radio
settings; complete packs for two languages cannot. The factory and retired
custom regions are no longer read by the firmware and have been reclaimed.
Changing the filesystem layout requires a filesystem backup, format, and
restore.

The board has no dedicated VBUS input. While the USB device stack is active,
host SOF frames provide the authoritative cable signal. After frames stop, the
firmware synchronizes mass storage, keeps the battery power latch asserted, and
uses a controlled reset to return ownership of the NOR to the application.
