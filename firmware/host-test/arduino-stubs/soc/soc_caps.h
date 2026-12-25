#pragma once
// What the ESP32 has, for the syntax checks only.
#define SOC_PCNT_SUPPORTED 1
#if defined(VEIN_STUB_USB_PORT)  // an ESP32-C3, C6 or S3
#define SOC_USB_SERIAL_JTAG_SUPPORTED 1
#endif
