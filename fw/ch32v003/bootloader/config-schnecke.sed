# rv003usb bootloader for the Schnecke (docs/bootloader.md): enter it by
# holding the button (PD7, to GND) while plugging in, or from the running
# firmware (machprog bootloader / update); otherwise start the firmware at
# once, with no timeout.
s|^//#define DISABLE_BOOTLOAD$|#define DISABLE_BOOTLOAD|
s|^//#define BOOTLOADER_BTN_PORT D$|#define BOOTLOADER_BTN_PORT D|
s|^//#define BOOTLOADER_BTN_PIN 2$|#define BOOTLOADER_BTN_PIN 7|
s|^//#define BOOTLOADER_BTN_TRIG_LEVEL 0 |#define BOOTLOADER_BTN_TRIG_LEVEL 0 |
s|^//#define BOOTLOADER_BTN_PULL 1 |#define BOOTLOADER_BTN_PULL 1 |
s|^#define BOOTLOADER_TIMEOUT_PWR 67$|#define BOOTLOADER_TIMEOUT_PWR 0|
s|^// #define SOFT_REBOOT_TO_BOOTLOADER$|#define SOFT_REBOOT_TO_BOOTLOADER|
