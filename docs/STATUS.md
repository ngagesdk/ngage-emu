# Status

The emulator boots to the home screen and runs games from a memory card. This is how far each part is.

| Part | Status |
| --- | --- |
| ARM9 processor (ARM, Thumb, MMU) | Done; cycle counts measured on a real N-Gage |
| Caches, write buffer, RAM and flash timing | Done; measured on a real N-Gage |
| Timers and interrupts | Done |
| N-Gage QD | Boots V4.60 to the home screen and runs games from a memory card (Glimmerati, SonicN and One tried); timing and many register values measured on a real QD |
| Screen | Works |
| Keypad | Works |
| Memory card (MMC) | Works |
| Audio DSP and sound | Works; ring tone volume is a guess |
| SIM card | A made-up test card, with a PIN if wanted |
| Phone network (cellular DSP) | Simulated cell: signal shows, data connections work and can reach the Internet; calls connect, with two test tones in place of a voice; text messages both ways (from the monitor). The DSP's own firmware can run instead of the stand-in: registers with the cell and opens data connections, but takes about twice as long to run |
| Bluetooth | Stand-in, or a host Bluetooth controller passed through; the module's own firmware is being brought up |
| Battery, charger, power sensors | Fixed values, which can be changed while it runs, or a model of the battery (BL-5C, on the QD BL-6C) with a charger |
| Linux | Starts in the place of Symbian, with a menu of its own; starts on a real NEM-4 too. See [Linux on the N-Gage](LINUX.md) |

Details: [Accuracy and limitations](ACCURACY.md) and [Known issues](KNOWN-ISSUES.md).
