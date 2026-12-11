#pragma once

#define CFG_TUSB_OS OPT_OS_FREERTOS
// TinyUSB stringifies this prefix, so the slash must follow freertos.
// clang-format off
#define CFG_TUSB_OS_INC_PATH freertos/
// clang-format on
#define CFG_TUSB_RHPORT0_MODE  (OPT_MODE_DEVICE | OPT_MODE_FULL_SPEED)
#define CFG_TUD_ENDPOINT0_SIZE 64
#define CFG_TUD_MSC            1
#define CFG_TUD_MSC_EP_BUFSIZE 512
#define CFG_TUD_CDC            1
#define CFG_TUD_CDC_RX_BUFSIZE 256
#define CFG_TUD_CDC_TX_BUFSIZE 256
#define CFG_TUD_CDC_EP_BUFSIZE 64
