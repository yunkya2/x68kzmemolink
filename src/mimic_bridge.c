/*
 * Copyright (c) 2026 Yuichi Nakamura (@yunkya2)
 *
 * The MIT License (MIT)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <stdint.h>
#include <string.h>
#include <stdio.h>

#include "FreeRTOS.h"
#include "task.h"
#include "tusb.h"
#include "pico/unique_id.h"
#include "pico/cyw43_arch.h"
#include "hci.h"
#include "l2cap.h"
#include "gap.h"
#include "btstack_util.h"
#include "btstack_event.h"
#include "bluetooth_data_types.h"
#include "ble/att_db.h"
#include "ble/att_server.h"
#include "ble/sm.h"
#include "btstack_run_loop.h"
#include "hci_dump.h"

#include "remote_disk.h"
#include "mimic_bridge.h"
#include "config_file.h"
#include "mimicx_ble_midi.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#if MEMOLINK_BLE_TRACE
#define BLE_TRACE(...) printf(__VA_ARGS__)
#else
#define BLE_TRACE(...) ((void)0)
#endif

#define MIMIC_PROTOCOL_MAJOR 0
#define MIMIC_PROTOCOL_MINOR 11
#define MIMIC_FIRMWARE_MAJOR 1
#define MIMIC_FIRMWARE_MINOR 0
#define MIMIC_FIRMWARE_PATCH 0

#define MIMIC_MFR_ID 0x7d
#define MIMIC_SUB_ID 0x01

#define MIMIC_CMD_IDENTIFY_REQUEST 0x01
#define MIMIC_CMD_IDENTIFY_RESPONSE 0x02
#define MIMIC_CMD_CAPABILITY_REQUEST 0x03
#define MIMIC_CMD_CAPABILITY_RESPONSE 0x04
#define MIMIC_CMD_TARGET_RX 0x05
#define MIMIC_CMD_ACK 0x06
#define MIMIC_CMD_HEART_BEAT 0x08
#define MIMIC_CMD_DISCONNECT 0x09
#define MIMIC_CMD_BRIDGE_LINK_INFO_REQUEST 0x0d
#define MIMIC_CMD_BRIDGE_LINK_INFO_RESPONSE 0x0e
#define MIMIC_CMD_SET_CONFIG 0x10
#define MIMIC_CMD_GET_CONFIG 0x11
#define MIMIC_CMD_CONFIG_RESPONSE 0x12
#define MIMIC_CMD_SET_LED 0x20
#define MIMIC_CMD_SET_LED_BLINK 0x21
#define MIMIC_CMD_RESET 0x7f

#define MIMIC_ACK_OK 0x00
#define MIMIC_ACK_UNKNOWN_COMMAND 0x01
#define MIMIC_ACK_UNKNOWN_KEY 0x02
#define MIMIC_ACK_INVALID_VALUE 0x03

#define MIMIC_CHANNEL_KEYBOARD 1
#define MIMIC_LED_REQUEST_NOTE 0x7f

/* USB HID LED output report bits */
#define HID_LED_CAPS_LOCK 0x02
#define HID_LED_KANA 0x10

/* X68000 keyboard LED control command (bit7=1, 0=on / 1=off) */
#define X68K_LED_KANA 0x01
#define X68K_LED_CAPS 0x08
#define MIMIC_CHANNEL_MOUSE 2
#define MIMIC_CHANNEL_GAMEPAD 0
#define MIMIC_PAD_UP 1
#define MIMIC_PAD_DOWN 2
#define MIMIC_PAD_LEFT 3
#define MIMIC_PAD_RIGHT 4
#define MIMIC_PAD_A 6
#define MIMIC_PAD_B 7
#define MIMIC_PAD_START 10
#define MIMIC_PAD_X 11
#define MIMIC_PAD_Y 12
#define MIMIC_PAD_RUN 21
#define MIMIC_PAD_SELECT 22
#define MIMIC_TARGET_X68000 2

#define BLE_MIDI_TX_BUFFER_SIZE 512
#define BLE_MIDI_RX_SYSEX_MAX 96

#define MOUSE_CC_DX 0x30
#define MOUSE_CC_DY 0x31
#define MOUSE_CC_WHEEL 0x32

/****************************************************************************
 * Private Types
 ****************************************************************************/

struct keymap_entry {
  uint8_t scancode;
  uint8_t keycode;
  uint8_t modifier;
};

/****************************************************************************
 * Private Data
 ****************************************************************************/

static const struct keymap_entry g_keymap[] = {
  {0x01, HID_KEY_ESCAPE, 0},
  {0x02, HID_KEY_1, 0},
  {0x03, HID_KEY_2, 0},
  {0x04, HID_KEY_3, 0},
  {0x05, HID_KEY_4, 0},
  {0x06, HID_KEY_5, 0},
  {0x07, HID_KEY_6, 0},
  {0x08, HID_KEY_7, 0},
  {0x09, HID_KEY_8, 0},
  {0x0a, HID_KEY_9, 0},
  {0x0b, HID_KEY_0, 0},
  {0x0c, HID_KEY_MINUS, 0},
  {0x0d, HID_KEY_EQUAL, 0},
  {0x0e, HID_KEY_KANJI3, 0},
  {0x0f, HID_KEY_BACKSPACE, 0},
  {0x10, HID_KEY_TAB, 0},
  {0x11, HID_KEY_Q, 0},
  {0x12, HID_KEY_W, 0},
  {0x13, HID_KEY_E, 0},
  {0x14, HID_KEY_R, 0},
  {0x15, HID_KEY_T, 0},
  {0x16, HID_KEY_Y, 0},
  {0x17, HID_KEY_U, 0},
  {0x18, HID_KEY_I, 0},
  {0x19, HID_KEY_O, 0},
  {0x1a, HID_KEY_P, 0},
  {0x1b, HID_KEY_BRACKET_LEFT, 0},
  {0x1c, HID_KEY_BRACKET_RIGHT, 0},
  {0x1d, HID_KEY_ENTER, 0},
  {0x1e, HID_KEY_A, 0},
  {0x1f, HID_KEY_S, 0},
  {0x20, HID_KEY_D, 0},
  {0x21, HID_KEY_F, 0},
  {0x22, HID_KEY_G, 0},
  {0x23, HID_KEY_H, 0},
  {0x24, HID_KEY_J, 0},
  {0x25, HID_KEY_K, 0},
  {0x26, HID_KEY_L, 0},
  {0x27, HID_KEY_SEMICOLON, 0},
  {0x28, HID_KEY_APOSTROPHE, 0},
  {0x29, HID_KEY_EUROPE_1, 0},
  {0x2a, HID_KEY_Z, 0},
  {0x2b, HID_KEY_X, 0},
  {0x2c, HID_KEY_C, 0},
  {0x2d, HID_KEY_V, 0},
  {0x2e, HID_KEY_B, 0},
  {0x2f, HID_KEY_N, 0},
  {0x30, HID_KEY_M, 0},
  {0x31, HID_KEY_COMMA, 0},
  {0x32, HID_KEY_PERIOD, 0},
  {0x33, HID_KEY_SLASH, 0},
  {0x34, HID_KEY_KANJI1, 0},
  {0x35, HID_KEY_SPACE, 0},
  {0x36, HID_KEY_HOME, 0},
  {0x37, HID_KEY_DELETE, 0},
  {0x38, HID_KEY_PAGE_UP, 0},
  {0x39, HID_KEY_PAGE_DOWN, 0},
  {0x3a, HID_KEY_END, 0},             // UNDO : End
  {0x3b, HID_KEY_ARROW_LEFT, 0},
  {0x3c, HID_KEY_ARROW_UP, 0},
  {0x3d, HID_KEY_ARROW_RIGHT, 0},
  {0x3e, HID_KEY_ARROW_DOWN, 0},
  {0x3f, HID_KEY_NUM_LOCK, 0},
  {0x40, HID_KEY_KEYPAD_DIVIDE, 0},
  {0x41, HID_KEY_KEYPAD_MULTIPLY, 0},
  {0x42, HID_KEY_KEYPAD_SUBTRACT, 0},
  {0x43, HID_KEY_KEYPAD_7, 0},
  {0x44, HID_KEY_KEYPAD_8, 0},
  {0x45, HID_KEY_KEYPAD_9, 0},
  {0x46, HID_KEY_KEYPAD_ADD, 0},
  {0x47, HID_KEY_KEYPAD_4, 0},
  {0x48, HID_KEY_KEYPAD_5, 0},
  {0x49, HID_KEY_KEYPAD_6, 0},
  {0x4a, HID_KEY_KEYPAD_EQUAL, 0},
  {0x4b, HID_KEY_KEYPAD_1, 0},
  {0x4c, HID_KEY_KEYPAD_2, 0},
  {0x4d, HID_KEY_KEYPAD_3, 0},
  {0x4e, HID_KEY_KEYPAD_ENTER, 0},
  {0x4f, HID_KEY_KEYPAD_0, 0},
  {0x50, HID_KEY_KEYPAD_COMMA, 0},
  {0x51, HID_KEY_KEYPAD_DECIMAL, 0},
  {0x52, HID_KEY_MUTE, 0},            // 記号 : Mute
  {0x53, HID_KEY_VOLUME_DOWN, 0},     // 登録 : Vol-
  {0x54, HID_KEY_VOLUME_UP, 0},       // HELP : Vol+
  {0x55, HID_KEY_ALT_LEFT, 0},        // XF1 : LAlt
  {0x56, HID_KEY_KANJI5, 0},          // XF2 : 無変換
  {0x57, HID_KEY_KANJI4, 0},          // XF3 : 変換
  {0x58, HID_KEY_KANJI2, 0},          // XF4 : カタカナ/ひらがな
  {0x59, HID_KEY_ALT_RIGHT, 0},       // XF5 : RAlt
  {0x5a, HID_KEY_PRINT_SCREEN, 0},    // かな : PrtSc
  {0x5b, HID_KEY_SCROLL_LOCK, 0},     // ローマ字 : ScrollLock
  {0x5c, HID_KEY_PAUSE, 0},           // コード入力 : Pause
  {0x5d, HID_KEY_CAPS_LOCK, 0},
  {0x5e, HID_KEY_INSERT, 0},
  {0x5f, HID_KEY_GUI_LEFT, 0},        // ひらがな : LWin
  {0x60, HID_KEY_GUI_RIGHT, 0},       // 全角 : RWin
  {0x61, HID_KEY_GRAVE, 0},           // BREAK : 半角/全角
  {0x62, HID_KEY_APPLICATION, 0},     // COPY :App
  {0x63, HID_KEY_F1, 0},
  {0x64, HID_KEY_F2, 0},
  {0x65, HID_KEY_F3, 0},
  {0x66, HID_KEY_F4, 0},
  {0x67, HID_KEY_F5, 0},
  {0x68, HID_KEY_F6, 0},
  {0x69, HID_KEY_F7, 0},
  {0x6a, HID_KEY_F8, 0},
  {0x6b, HID_KEY_F9, 0},
  {0x6c, HID_KEY_F10, 0},
  {0x70, 0, KEYBOARD_MODIFIER_LEFTSHIFT},
  {0x71, 0, KEYBOARD_MODIFIER_LEFTCTRL},
  {0x72, HID_KEY_F11, 0},             // OPT.1 : F11
  {0x73, HID_KEY_F12, 0},             // OPT.2 : F12
};

static const uint8_t g_adv_data[] = {
  2, BLUETOOTH_DATA_TYPE_FLAGS, 0x06,
  17, BLUETOOTH_DATA_TYPE_COMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS,
  0x00, 0xc7, 0xc4, 0x4e, 0xe3, 0x6c, 0x51, 0xa7,
  0x33, 0x4b, 0xe8, 0xed, 0x5a, 0x0e, 0xb8, 0x03,
};

_Static_assert(sizeof(g_adv_data) <= 31, "Legacy BLE advertising data exceeds 31 bytes");
_Static_assert(ML_CONFIG_MIMICNAME_MAX + 2 <= 31, "Legacy BLE scan response exceeds 31 bytes");

/* Scan response: length, local name type and the device name. */
static uint8_t g_scan_response[2 + ML_CONFIG_MIMICNAME_MAX];
static uint8_t g_scan_response_size;

static btstack_packet_callback_registration_t g_hci_event_registration;
static btstack_packet_callback_registration_t g_sm_event_registration;
static btstack_context_callback_registration_t g_send_request;
static btstack_timer_source_t g_send_retry_timer;
static att_service_handler_t g_att_service;

static volatile uint8_t g_led_report;
static volatile bool g_led_pending;
static hci_con_handle_t g_ble_con_handle = HCI_CON_HANDLE_INVALID;
static bool g_ble_notify_enabled;
static uint16_t g_midi_rx_handle;
static uint16_t g_midi_tx_handle;
static uint16_t g_midi_tx_ccc_handle;
static uint16_t g_midi_tx_ccc_value;

static bool g_initialized;

static uint8_t g_tx_fifo[BLE_MIDI_TX_BUFFER_SIZE];
static uint16_t g_tx_read;
static uint16_t g_tx_write;

static bool g_keyboard_pending;
static uint8_t g_keyboard_modifier;
static uint8_t g_keyboard_keys[6];

static bool g_mouse_pending;
static uint32_t g_gamepad_notes;
static bool g_gamepad_pending = true;
static uint8_t g_mouse_buttons;
static int16_t g_mouse_dx;
static int16_t g_mouse_dy;
static int16_t g_mouse_wheel;

static bool g_in_sysex;
static uint8_t g_sysex[BLE_MIDI_RX_SYSEX_MAX];
static size_t g_sysex_size;
static uint8_t g_running_status;
static uint8_t g_data[2];
static uint8_t g_data_size;
static uint8_t g_data_expected;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static void send_next_notification(void);
static void send_next_notification_callback(void *context);

static const struct keymap_entry *keymap_find(uint8_t scancode)
{
  for (size_t i = 0; i < sizeof(g_keymap) / sizeof(g_keymap[0]); i++) {
    if (g_keymap[i].scancode == scancode) {
      return &g_keymap[i];
    }
  }
  return NULL;
}

static int8_t midi_delta(uint8_t value)
{
  return (int8_t)value - 64;
}

static uint8_t midi_data_bytes(uint8_t status)
{
  switch (status & 0xf0) {
  case 0x80:
  case 0x90:
  case 0xa0:
  case 0xb0:
  case 0xe0:
    return 2;
  case 0xc0:
  case 0xd0:
    return 1;
  default:
    return 0;
  }
}

static uint16_t tx_fifo_used(void)
{
  if (g_tx_write >= g_tx_read) {
    return g_tx_write - g_tx_read;
  }
  return BLE_MIDI_TX_BUFFER_SIZE - (g_tx_read - g_tx_write);
}

static uint16_t tx_fifo_free(void)
{
  return BLE_MIDI_TX_BUFFER_SIZE - tx_fifo_used() - 1;
}

static void request_can_send_now(void)
{
  if (g_ble_con_handle != HCI_CON_HANDLE_INVALID && tx_fifo_used()) {
    g_send_request.callback = &send_next_notification_callback;
    uint8_t status =
        att_server_request_to_send_notification(&g_send_request,
                                                g_ble_con_handle);
    if (status) {
      BLE_TRACE("BLE MIDI notify request status=%u\r\n", (unsigned)status);
    } else {
      BLE_TRACE("BLE MIDI notify requested\n");
    }
    (void)status;

    btstack_run_loop_remove_timer(&g_send_retry_timer);
    btstack_run_loop_set_timer(&g_send_retry_timer, 50);
    btstack_run_loop_add_timer(&g_send_retry_timer);
  }
}

static bool enqueue_tx(const uint8_t *data, size_t size)
{
  if (!g_ble_notify_enabled) {
    g_tx_read = 0;
    g_tx_write = 0;
  }

  if (size > tx_fifo_free()) {
    while (tx_fifo_used() && size > tx_fifo_free()) {
      g_tx_read = (g_tx_read + 1) % BLE_MIDI_TX_BUFFER_SIZE;
    }
  }

  for (size_t i = 0; i < size; i++) {
    g_tx_fifo[g_tx_write] = data[i];
    g_tx_write = (g_tx_write + 1) % BLE_MIDI_TX_BUFFER_SIZE;
  }
  BLE_TRACE("BLE MIDI TX queued bytes=%u\r\n", (unsigned)size);
  request_can_send_now();
  return true;
}

static void enqueue_ack(uint8_t req_id, uint8_t status, uint8_t orig_cmd)
{
  uint8_t message[] = {
    0xf0, MIMIC_MFR_ID, MIMIC_SUB_ID, MIMIC_CMD_ACK,
    req_id, status, orig_cmd, 0xf7
  };

  enqueue_tx(message, sizeof(message));
}

static void enqueue_capability_response(uint8_t req_id, uint8_t status)
{
  uint8_t message[] = {
    0xf0, MIMIC_MFR_ID, MIMIC_SUB_ID, MIMIC_CMD_CAPABILITY_RESPONSE,
    req_id, status, 0xf7
  };

  enqueue_tx(message, sizeof(message));
}

static void enqueue_config_response(uint8_t req_id, uint8_t status, uint8_t key)
{
  uint8_t message[] = {
    0xf0, MIMIC_MFR_ID, MIMIC_SUB_ID, MIMIC_CMD_CONFIG_RESPONSE,
    req_id, status, key, 0xf7
  };

  enqueue_tx(message, sizeof(message));
}

static void enqueue_bridge_link_info_response(uint8_t req_id, uint8_t status)
{
  uint8_t message[] = {
    0xf0, MIMIC_MFR_ID, MIMIC_SUB_ID, MIMIC_CMD_BRIDGE_LINK_INFO_RESPONSE,
    req_id, status, 0xf7
  };

  enqueue_tx(message, sizeof(message));
}

static void enqueue_identify_response(void)
{
  uint8_t message[80];
  size_t pos = 0;
  char serial[PICO_UNIQUE_BOARD_ID_SIZE_BYTES * 2 + 1];
  const char *name = "MemoLink BLE Bridge";

  pico_get_unique_board_id_string(serial, sizeof(serial));

  message[pos++] = 0xf0;
  message[pos++] = MIMIC_MFR_ID;
  message[pos++] = MIMIC_SUB_ID;
  message[pos++] = MIMIC_CMD_IDENTIFY_RESPONSE;
  message[pos++] = MIMIC_PROTOCOL_MAJOR;
  message[pos++] = MIMIC_PROTOCOL_MINOR;
  message[pos++] = MIMIC_FIRMWARE_MAJOR;
  message[pos++] = MIMIC_FIRMWARE_MINOR;
  message[pos++] = MIMIC_FIRMWARE_PATCH;
  bool pad_enabled = ml_config_mimic_pad_enabled(ml_config_get());
  message[pos++] = pad_enabled ? 3 : 2;
  message[pos++] = MIMIC_CHANNEL_KEYBOARD;
  message[pos++] = 0x01;
  message[pos++] = MIMIC_TARGET_X68000;
  message[pos++] = MIMIC_CHANNEL_MOUSE;
  message[pos++] = 0x03;
  message[pos++] = MIMIC_TARGET_X68000;

  if (pad_enabled) {
    message[pos++] = MIMIC_CHANNEL_GAMEPAD;
    message[pos++] = 0x02;
    message[pos++] = MIMIC_TARGET_X68000;
  }

  for (size_t i = 0; i < 16; i++) {
    message[pos++] = (uint8_t)serial[i];
  }

  for (size_t i = 0; name[i] != '\0'; i++) {
    message[pos++] = (uint8_t)name[i];
  }

  message[pos++] = 0xf7;
  enqueue_tx(message, pos);
}

static void enqueue_target_rx(uint8_t channel, uint8_t value)
{
  uint8_t message[] = {
    0xf0, MIMIC_MFR_ID, MIMIC_SUB_ID, MIMIC_CMD_TARGET_RX,
    channel, (uint8_t)(value >> 4), (uint8_t)(value & 0x0f), 0xf7
  };

  enqueue_tx(message, sizeof(message));
}

static void keyboard_remove(uint8_t keycode)
{
  for (unsigned i = 0; i < sizeof(g_keyboard_keys); i++) {
    if (g_keyboard_keys[i] == keycode) {
      g_keyboard_keys[i] = 0;
    }
  }
}

static void keyboard_add(uint8_t keycode)
{
  for (unsigned i = 0; i < sizeof(g_keyboard_keys); i++) {
    if (g_keyboard_keys[i] == keycode) {
      return;
    }
  }
  for (unsigned i = 0; i < sizeof(g_keyboard_keys); i++) {
    if (g_keyboard_keys[i] == 0) {
      g_keyboard_keys[i] = keycode;
      return;
    }
  }
}

static void keyboard_update(uint8_t scancode, bool pressed)
{
  const struct keymap_entry *entry = keymap_find(scancode);
  if (!entry) {
    return;
  }

  uint8_t modifier = entry->modifier;
  if (ml_usb_x68000z_keyboard() &&
      entry->keycode >= HID_KEY_CONTROL_LEFT && entry->keycode <= HID_KEY_GUI_RIGHT) {
    modifier = 1u << (entry->keycode - HID_KEY_CONTROL_LEFT);
  }

  taskENTER_CRITICAL();
  if (modifier) {
    if (pressed) {
      g_keyboard_modifier |= modifier;
    } else {
      g_keyboard_modifier &= ~modifier;
    }
    g_keyboard_pending = true;
    taskEXIT_CRITICAL();
    return;
  }

  if (pressed) {
    keyboard_add(entry->keycode);
  } else {
    keyboard_remove(entry->keycode);
  }
  g_keyboard_pending = true;
  taskEXIT_CRITICAL();
}

static void mouse_update_button(uint8_t note, bool pressed)
{
  uint8_t mask;

  switch (note) {
  case 0:
    mask = MOUSE_BUTTON_LEFT;
    break;
  case 1:
    mask = MOUSE_BUTTON_RIGHT;
    break;
  case 2:
    mask = MOUSE_BUTTON_MIDDLE;
    break;
  default:
    return;
  }

  taskENTER_CRITICAL();
  if (pressed) {
    g_mouse_buttons |= mask;
  } else {
    g_mouse_buttons &= ~mask;
  }
  g_mouse_pending = true;
  taskEXIT_CRITICAL();
}

static void mouse_update_delta(uint8_t cc, int8_t delta)
{
  if (!delta) {
    return;
  }

  taskENTER_CRITICAL();
  switch (cc) {
  case MOUSE_CC_DX:
    g_mouse_dx += delta;
    break;
  case MOUSE_CC_DY:
    g_mouse_dy += delta;
    break;
  case MOUSE_CC_WHEEL:
    g_mouse_wheel += delta;
    break;
  default:
    taskEXIT_CRITICAL();
    return;
  }
  g_mouse_pending = true;
  taskEXIT_CRITICAL();
}

static void gamepad_update(uint8_t note, bool pressed)
{
  if (note < MIMIC_PAD_UP || note > MIMIC_PAD_SELECT) {
    return;
  }

  uint32_t mask = 1u << note;
  taskENTER_CRITICAL();
  uint32_t notes = pressed ? g_gamepad_notes | mask : g_gamepad_notes & ~mask;
  if (notes != g_gamepad_notes) {
    g_gamepad_notes = notes;
    g_gamepad_pending = true;
  }
  taskEXIT_CRITICAL();
}

static uint8_t gamepad_axis(uint32_t notes, unsigned negative, unsigned positive)
{
  bool low = (notes & (1u << negative)) != 0;
  bool high = (notes & (1u << positive)) != 0;

  return low == high ? 0x7f : low ? 0x00 : 0xff;
}

static void send_gamepad(void)
{
  bool ready = tud_hid_n_ready(ML_HID_GAMEPAD);
#if MEMOLINK_BLE_TRACE
  static int previous_state = -1;
  bool mounted = tud_mounted();
  bool suspended = tud_suspended();
  int state = (mounted ? 1 : 0) | (suspended ? 2 : 0) | (ready ? 4 : 0);

  if (state != previous_state) {
    BLE_TRACE("Gamepad USB state: mounted=%u suspended=%u ready=%u\n",
              (unsigned)mounted, (unsigned)suspended, (unsigned)ready);
    previous_state = state;
  }
#endif
  if (!ready) {
    return;
  }

  taskENTER_CRITICAL();
  bool pending = g_gamepad_pending;
  uint32_t notes = g_gamepad_notes;
  g_gamepad_pending = false;
  taskEXIT_CRITICAL();
  if (!pending) {
    return;
  }

  uint8_t report[] = {
    ((notes & (1u << MIMIC_PAD_A)) ? 0x04 : 0) |
    ((notes & (1u << MIMIC_PAD_B)) ? 0x02 : 0) |
    ((notes & (1u << MIMIC_PAD_X)) ? 0x10 : 0) |
    ((notes & (1u << MIMIC_PAD_Y)) ? 0x20 : 0),
    ((notes & (1u << MIMIC_PAD_SELECT)) ? 0x01 : 0) |
    ((notes & ((1u << MIMIC_PAD_START) | (1u << MIMIC_PAD_RUN))) ? 0x02 : 0),
    gamepad_axis(notes, MIMIC_PAD_LEFT, MIMIC_PAD_RIGHT),
    gamepad_axis(notes, MIMIC_PAD_UP, MIMIC_PAD_DOWN),
  };

  if (!tud_hid_n_report(ML_HID_GAMEPAD, 0, report, sizeof(report))) {
    BLE_TRACE("Gamepad USB report failed\n");
    taskENTER_CRITICAL();
    g_gamepad_pending = true;
    taskEXIT_CRITICAL();
  } else {
    BLE_TRACE("Gamepad USB queued: %02x %02x %02x %02x\n",
              (unsigned)report[0], (unsigned)report[1],
              (unsigned)report[2], (unsigned)report[3]);
  }
}

static void handle_midi_message(uint8_t status, const uint8_t *payload)
{
  uint8_t channel = status & 0x0f;
  uint8_t type = status & 0xf0;

  if (type == 0x90 || type == 0x80) {
    bool pressed = type == 0x90 && payload[1] != 0;
    BLE_TRACE("MIDI note: ch=%u note=%u pressed=%u\n",
              (unsigned)channel, (unsigned)payload[0], (unsigned)pressed);
    if (channel == MIMIC_CHANNEL_KEYBOARD && payload[0] == MIMIC_LED_REQUEST_NOTE) {
      /* 0xFF (note off 0x7F) はアプリからの LED 状態の送出要求 */
      if (!pressed) {
        g_led_pending = true;
      }
    } else if (channel == MIMIC_CHANNEL_KEYBOARD) {
      keyboard_update(payload[0], pressed);
    } else if (channel == MIMIC_CHANNEL_MOUSE) {
      mouse_update_button(payload[0], pressed);
    } else if (channel == MIMIC_CHANNEL_GAMEPAD &&
               ml_config_mimic_pad_enabled(ml_config_get())) {
      BLE_TRACE("Gamepad MIDI: ch=%u note=%u pressed=%u\n",
                (unsigned)channel, (unsigned)payload[0], (unsigned)pressed);
      gamepad_update(payload[0], pressed);
    }
    return;
  }

  if (type == 0xb0 && channel == MIMIC_CHANNEL_MOUSE) {
    mouse_update_delta(payload[0], midi_delta(payload[1]));
  }
}

static void handle_sysex(const uint8_t *message, size_t size)
{
  uint8_t cmd;

  if (size < 5 || message[0] != 0xf0 || message[size - 1] != 0xf7 ||
      message[1] != MIMIC_MFR_ID || message[2] != MIMIC_SUB_ID) {
    return;
  }

  cmd = message[3];
  switch (cmd) {
  case MIMIC_CMD_IDENTIFY_REQUEST:
    BLE_TRACE("BLE MIDI IDENTIFY_REQUEST\n");
    enqueue_identify_response();
    return;
  case MIMIC_CMD_CAPABILITY_REQUEST:
    if (size >= 6) {
      enqueue_capability_response(message[4], MIMIC_ACK_OK);
    }
    return;
  case MIMIC_CMD_DISCONNECT:
    taskENTER_CRITICAL();
    g_gamepad_notes = 0;
    g_gamepad_pending = true;
    taskEXIT_CRITICAL();
    if (size >= 6) {
      enqueue_ack(message[4], MIMIC_ACK_OK, cmd);
    }
    return;
  case MIMIC_CMD_HEART_BEAT:
  case MIMIC_CMD_SET_CONFIG:
  case MIMIC_CMD_SET_LED:
  case MIMIC_CMD_SET_LED_BLINK:
  case MIMIC_CMD_RESET:
    if (size >= 6) {
      enqueue_ack(message[4], MIMIC_ACK_OK, cmd);
    }
    return;
  case MIMIC_CMD_GET_CONFIG:
    if (size >= 7) {
      enqueue_config_response(message[4], MIMIC_ACK_UNKNOWN_KEY, message[5]);
    }
    return;
  case MIMIC_CMD_BRIDGE_LINK_INFO_REQUEST:
    if (size >= 6) {
      enqueue_bridge_link_info_response(message[4], MIMIC_ACK_UNKNOWN_COMMAND);
    }
    return;
  default:
    if (size >= 6) {
      enqueue_ack(message[4], MIMIC_ACK_UNKNOWN_COMMAND, cmd);
    }
    return;
  }
}

static void midi_parser_reset(void)
{
  g_in_sysex = false;
  g_sysex_size = 0;
  g_running_status = 0;
  g_data_size = 0;
  g_data_expected = 0;
}

static void feed_midi(uint8_t byte)
{
  if (byte >= 0xf8) {
    return;
  }

  if (g_in_sysex) {
    if (g_sysex_size < sizeof(g_sysex)) {
      g_sysex[g_sysex_size++] = byte;
    }
    if (byte == 0xf7) {
      handle_sysex(g_sysex, g_sysex_size);
      g_in_sysex = false;
      g_sysex_size = 0;
    }
    return;
  }

  if (byte == 0xf0) {
    g_in_sysex = true;
    g_sysex_size = 0;
    if (g_sysex_size < sizeof(g_sysex)) {
      g_sysex[g_sysex_size++] = byte;
    }
    return;
  }

  if (byte & 0x80) {
    g_running_status = byte;
    g_data_size = 0;
    g_data_expected = midi_data_bytes(byte);
    return;
  }

  if (!g_running_status || g_data_expected == 0) {
    return;
  }

  g_data[g_data_size++] = byte;
  if (g_data_size == g_data_expected) {
    handle_midi_message(g_running_status, g_data);
    g_data_size = 0;
  }
}

static void decode_ble_midi_packet(const uint8_t *buffer, uint16_t size)
{
  uint16_t i;

  if (size > 1 && (buffer[0] & 0xc0) == 0x80) {
    i = 1;
  } else {
    i = 0;
  }

  while (i < size) {
    uint8_t byte = buffer[i++];

    if (byte & 0x80) {
      if (i >= size) {
        break;
      }
      feed_midi(buffer[i++]);
      continue;
    }

    feed_midi(byte);
  }
}

static uint16_t gap_name_read(hci_con_handle_t con_handle, uint16_t attribute_handle,
                              uint16_t offset, uint8_t *buffer,
                              uint16_t buffer_size)
{
  UNUSED(con_handle);

  if (attribute_handle == ATT_CHARACTERISTIC_GAP_DEVICE_NAME_01_VALUE_HANDLE) {
    const char *name = ml_config_mimic_name(ml_config_get());

    return att_read_callback_handle_blob((const uint8_t *)name, strlen(name),
                                         offset, buffer, buffer_size);
  }
  return 0;
}

static uint16_t att_read(hci_con_handle_t con_handle, uint16_t attribute_handle,
                         uint16_t offset, uint8_t *buffer,
                         uint16_t buffer_size)
{
  UNUSED(con_handle);
  UNUSED(offset);
  UNUSED(buffer_size);

  if (attribute_handle == g_midi_tx_ccc_handle) {
    if (buffer) {
      little_endian_store_16(buffer, 0, g_midi_tx_ccc_value);
    }
    return 2;
  }
  return 0;
}

static int att_write(hci_con_handle_t con_handle, uint16_t attribute_handle,
                     uint16_t transaction_mode, uint16_t offset, uint8_t *buffer,
                     uint16_t buffer_size)
{
  UNUSED(offset);

  BLE_TRACE("BLE MIDI ATT write handle=%04x bytes=%u\r\n",
         (unsigned)attribute_handle, (unsigned)buffer_size);

  if (transaction_mode != ATT_TRANSACTION_MODE_NONE) {
    return 0;
  }

  if (attribute_handle == g_midi_rx_handle && buffer_size > 1) {
    BLE_TRACE("BLE MIDI RX:");
    for (uint16_t i = 0; i < buffer_size; i++) {
      BLE_TRACE(" %02x", (unsigned)buffer[i]);
    }
    BLE_TRACE("\n");
    decode_ble_midi_packet(buffer, buffer_size);
  }

  if (attribute_handle == g_midi_tx_ccc_handle && buffer_size >= 2) {
    g_midi_tx_ccc_value = little_endian_read_16(buffer, 0);
    g_ble_notify_enabled = g_midi_tx_ccc_value != 0;
    g_ble_con_handle = con_handle;
    BLE_TRACE("BLE MIDI notify %s con=%04x\r\n",
           g_ble_notify_enabled ? "enabled" : "disabled",
           (unsigned)g_ble_con_handle);
    request_can_send_now();
  }

  return 0;
}

static void send_next_notification(void)
{
  uint16_t mtu;
  uint8_t ble_packet[80];
  size_t payload_len;
  uint16_t ts;
  uint8_t ts_lo;

  if (g_ble_con_handle == HCI_CON_HANDLE_INVALID || !g_ble_notify_enabled ||
      !tx_fifo_used()) {
    return;
  }

  mtu = att_server_get_mtu(g_ble_con_handle);
  size_t payload_max = mtu > 3 ? mtu - 3 : 20;
  if (payload_max > 20) {
    payload_max = 20;
  }
  if (payload_max < 5) {
    payload_max = 5;
  }

  ts = (uint16_t)(to_ms_since_boot(get_absolute_time()) & 0x1fff);
  ble_packet[0] = 0x80 | (ts >> 7);

  size_t read_pos = g_tx_read;
  payload_len = 1;
  ts_lo = 0x80 | (ts & 0x7f);
  bool first_midi = g_tx_fifo[read_pos] == 0xf0;

  while (read_pos != g_tx_write && payload_len < payload_max) {
    uint8_t byte = g_tx_fifo[read_pos];
    bool needs_ts = first_midi || byte == 0xf7;

    if (needs_ts) {
      if (payload_len + 2 > payload_max) {
        break;
      }
      ble_packet[payload_len++] = ts_lo;
      ble_packet[payload_len++] = byte;
      read_pos = (read_pos + 1) % BLE_MIDI_TX_BUFFER_SIZE;
      first_midi = false;
    } else {
      ble_packet[payload_len++] = byte;
      read_pos = (read_pos + 1) % BLE_MIDI_TX_BUFFER_SIZE;
    }
  }

  uint8_t status = att_server_notify(g_ble_con_handle, g_midi_tx_handle, ble_packet,
                                     (uint16_t)payload_len);
  if (status) {
    BLE_TRACE("BLE MIDI notify failed status=%u\r\n", (unsigned)status);
  } else {
    g_tx_read = read_pos;
    BLE_TRACE("BLE MIDI notified bytes=%u data=",
           (unsigned)payload_len);
    for (uint16_t i = 0; i < payload_len; i++) {
      BLE_TRACE("%02x ", ble_packet[i]);
    }
    BLE_TRACE("\n");
  }
  if (tx_fifo_used()) {
    btstack_run_loop_remove_timer(&g_send_retry_timer);
    btstack_run_loop_set_timer(&g_send_retry_timer, 20);
    btstack_run_loop_add_timer(&g_send_retry_timer);
  }
}

static void send_next_notification_callback(void *context)
{
  UNUSED(context);
  BLE_TRACE("BLE MIDI CAN_SEND callback\n");
  send_next_notification();
}

static void send_retry_handler(struct btstack_timer_source *timer)
{
  UNUSED(timer);
  if (tx_fifo_used()) {
    request_can_send_now();
  }
}

static void btstack_packet_handler(uint8_t packet_type, uint16_t channel,
                                   uint8_t *packet, uint16_t size)
{
  UNUSED(channel);
  UNUSED(size);

  if (packet_type != HCI_EVENT_PACKET) {
    return;
  }

  switch (hci_event_packet_get_type(packet)) {
  case BTSTACK_EVENT_STATE:
    if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING) {
      bd_addr_t null_addr = {0};
      gap_advertisements_set_params(0x0030, 0x0030, 0, 0, null_addr, 0x07, 0);
      gap_advertisements_set_data(sizeof(g_adv_data), (uint8_t *)g_adv_data);
      gap_scan_response_set_data(g_scan_response_size, g_scan_response);
      gap_advertisements_enable(1);
      BLE_TRACE("BLE MIDI advertising\n");
    }
    break;
  case HCI_EVENT_META_GAP:
    if (hci_event_gap_meta_get_subevent_code(packet) ==
        GAP_SUBEVENT_LE_CONNECTION_COMPLETE) {
      uint8_t status =
          gap_subevent_le_connection_complete_get_status(packet);
      if (status) {
        BLE_TRACE("BLE MIDI LE connect failed status=%u\r\n",
               (unsigned)status);
        gap_advertisements_enable(1);
        break;
      }
      g_ble_con_handle =
          gap_subevent_le_connection_complete_get_connection_handle(packet);
      BLE_TRACE("BLE MIDI LE connected con=%04x interval=%u latency=%u timeout=%u\r\n",
             (unsigned)g_ble_con_handle,
             (unsigned)gap_subevent_le_connection_complete_get_conn_interval(packet),
             (unsigned)gap_subevent_le_connection_complete_get_conn_latency(packet),
             (unsigned)gap_subevent_le_connection_complete_get_supervision_timeout(packet));
    }
    break;
  case ATT_EVENT_CONNECTED:
    g_ble_con_handle = att_event_connected_get_handle(packet);
    BLE_TRACE("BLE MIDI ATT connected con=%04x\r\n",
           (unsigned)g_ble_con_handle);
    break;
  case ATT_EVENT_MTU_EXCHANGE_COMPLETE:
    BLE_TRACE("BLE MIDI MTU con=%04x mtu=%u\r\n",
           (unsigned)att_event_mtu_exchange_complete_get_handle(packet),
           (unsigned)att_event_mtu_exchange_complete_get_MTU(packet));
    break;
  case HCI_EVENT_DISCONNECTION_COMPLETE:
    BLE_TRACE("BLE MIDI disconnected con=%04x reason=%u\r\n",
           (unsigned)hci_event_disconnection_complete_get_connection_handle(packet),
           (unsigned)hci_event_disconnection_complete_get_reason(packet));
    if (hci_event_disconnection_complete_get_connection_handle(packet) == g_ble_con_handle) {
      g_ble_con_handle = HCI_CON_HANDLE_INVALID;
      g_ble_notify_enabled = false;
      g_midi_tx_ccc_value = 0;
      g_tx_read = 0;
      g_tx_write = 0;
      midi_parser_reset();
      taskENTER_CRITICAL();
      g_gamepad_notes = 0;
      g_gamepad_pending = true;
      taskEXIT_CRITICAL();
      btstack_run_loop_remove_timer(&g_send_retry_timer);
      gap_advertisements_enable(1);
    }
    break;
  case ATT_EVENT_CAN_SEND_NOW:
    send_next_notification();
    break;
  default:
    break;
  }
}

#if MEMOLINK_BLE_TRACE
static void log_gatt_packet(uint8_t type, uint8_t incoming, uint8_t *packet,
                            uint16_t size)
{
  if (type != HCI_ACL_DATA_PACKET || size < 9 ||
      ((little_endian_read_16(packet, 0) >> 12) & 3) == 1) {
    return;
  }

  uint16_t cid = little_endian_read_16(packet, 6);
  if (cid == 4 || cid == 6) {
    printf("BLE %s %s opcode=%02x len=%u\n", cid == 4 ? "ATT" : "SMP",
           incoming ? "RX" : "TX", (unsigned)packet[8],
           (unsigned)little_endian_read_16(packet, 4));
  }
}

static void log_btstack_message(int level, const char *format, va_list args)
{
  UNUSED(level);
  vprintf(format, args);
  puts("");
}

static const hci_dump_t g_gatt_log = {
  .log_packet = log_gatt_packet,
  .log_message = log_btstack_message,
};

#endif

static void sm_packet_handler(uint8_t packet_type, uint16_t channel,
                              uint8_t *packet, uint16_t size)
{
  UNUSED(channel);
  UNUSED(size);

  if (packet_type != HCI_EVENT_PACKET) {
    return;
  }

  switch (hci_event_packet_get_type(packet)) {
  case SM_EVENT_JUST_WORKS_REQUEST:
    BLE_TRACE("BLE pairing: accepting Just Works\n");
    sm_just_works_confirm(sm_event_just_works_request_get_handle(packet));
    break;
  case SM_EVENT_PAIRING_COMPLETE:
    BLE_TRACE("BLE pairing complete: status=%u reason=%u\n",
              (unsigned)sm_event_pairing_complete_get_status(packet),
              (unsigned)sm_event_pairing_complete_get_reason(packet));
    break;
  default:
    break;
  }
}

static bool setup_gatt_handles(void)
{
  g_midi_rx_handle =
      ATT_CHARACTERISTIC_7772E5DB_3868_4112_A1A9_F2669D106BF3_01_VALUE_HANDLE;
  g_midi_tx_handle = g_midi_rx_handle;
  g_midi_tx_ccc_handle =
      ATT_CHARACTERISTIC_7772E5DB_3868_4112_A1A9_F2669D106BF3_01_CLIENT_CONFIGURATION_HANDLE;

  if (!g_midi_rx_handle || !g_midi_tx_ccc_handle) {
    return false;
  }

  return true;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

bool ml_mimic_init(void)
{
  if (g_initialized) {
    return true;
  }

  if (!ml_network_ensure_wifi_init()) {
    return false;
  }

  l2cap_init();
  sm_init();
  sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
  sm_set_authentication_requirements(SM_AUTHREQ_BONDING);
  g_sm_event_registration.callback = sm_packet_handler;
  sm_add_event_handler(&g_sm_event_registration);
  const char *name = ml_config_mimic_name(ml_config_get());
  size_t name_length = strlen(name);

  g_scan_response[0] = 1 + name_length;
  g_scan_response[1] = BLUETOOTH_DATA_TYPE_COMPLETE_LOCAL_NAME;
  memcpy(&g_scan_response[2], name, name_length);
  g_scan_response_size = 2 + name_length;

  att_server_init(profile_data, gap_name_read, NULL);
  if (!setup_gatt_handles()) {
    return false;
  }

  g_att_service.start_handle =
      ATT_SERVICE_03B80E5A_EDE8_4B33_A751_6CE34EC4C700_START_HANDLE;
  g_att_service.end_handle =
      ATT_SERVICE_03B80E5A_EDE8_4B33_A751_6CE34EC4C700_END_HANDLE;
  g_att_service.read_callback = &att_read;
  g_att_service.write_callback = &att_write;
  att_server_register_service_handler(&g_att_service);

  att_server_register_packet_handler(&btstack_packet_handler);
  g_hci_event_registration.callback = &btstack_packet_handler;
  hci_add_event_handler(&g_hci_event_registration);

  midi_parser_reset();
  g_ble_notify_enabled = false;
  g_ble_con_handle = HCI_CON_HANDLE_INVALID;
  g_send_retry_timer.process = &send_retry_handler;
#if MEMOLINK_BLE_TRACE
  hci_dump_init(&g_gatt_log);
#endif
  hci_power_control(HCI_POWER_ON);

  g_initialized = true;
  return true;
}

void ml_mimic_poll(void)
{
  uint8_t modifier;
  uint8_t keys[6];
  bool keyboard_pending;
  uint8_t buttons;
  int16_t dx;
  int16_t dy;
  int16_t wheel;
  bool mouse_pending;
  bool led_pending;
  uint8_t led_report;

  taskENTER_CRITICAL();
  keyboard_pending = g_keyboard_pending;

  mouse_pending = g_mouse_pending;
  buttons = g_mouse_buttons;
  dx = g_mouse_dx;
  dy = g_mouse_dy;
  wheel = g_mouse_wheel;
  taskEXIT_CRITICAL();

  if (keyboard_pending && tud_hid_n_ready(ML_HID_KEYBOARD)) {
    taskENTER_CRITICAL();
    modifier = g_keyboard_modifier;
    memcpy(keys, g_keyboard_keys, sizeof(keys));
    g_keyboard_pending = false;
    taskEXIT_CRITICAL();

    if (!tud_hid_n_keyboard_report(ML_HID_KEYBOARD, 0, modifier, keys)) {
      taskENTER_CRITICAL();
      g_keyboard_pending = true;
      taskEXIT_CRITICAL();
      puts("USB HID keyboard report failed");
    }
  }

  if (mouse_pending && tud_hid_n_ready(ML_HID_MOUSE)) {
    int8_t send_dx = (dx < -127) ? -127 : (dx > 127 ? 127 : (int8_t)dx);
    int8_t send_dy = (dy < -127) ? -127 : (dy > 127 ? 127 : (int8_t)dy);
    int8_t send_wheel = (wheel < -127) ? -127 : (wheel > 127 ? 127 : (int8_t)wheel);

    tud_hid_n_mouse_report(ML_HID_MOUSE, 2, buttons, send_dx, send_dy,
                           send_wheel, 0);

    taskENTER_CRITICAL();
    g_mouse_dx -= send_dx;
    g_mouse_dy -= send_dy;
    g_mouse_wheel -= send_wheel;
    g_mouse_pending = g_mouse_dx || g_mouse_dy || g_mouse_wheel;
    taskEXIT_CRITICAL();
  }
  if (ml_config_mimic_pad_enabled(ml_config_get())) {
    send_gamepad();
  }

  taskENTER_CRITICAL();
  led_pending = g_led_pending;
  led_report = g_led_report;
  g_led_pending = false;
  taskEXIT_CRITICAL();

  if (led_pending) {
    /* BTstack のスレッドと排他するため async context のロックを取る */
    cyw43_arch_lwip_begin();
    enqueue_target_rx(MIMIC_CHANNEL_KEYBOARD, 0x80 | (~led_report & 0x7f));
    cyw43_arch_lwip_end();
  }
}

#if MEMOLINK_BLE_TRACE
void tud_hid_report_complete_cb(uint8_t instance, const uint8_t *report, uint16_t len)
{
  UNUSED(report);
  if (instance == ML_HID_GAMEPAD) {
    BLE_TRACE("Gamepad USB complete: len=%u\n", (unsigned)len);
  }
}
#endif

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id,
                               hid_report_type_t report_type, uint8_t *buffer,
                               uint16_t reqlen)
{
  UNUSED(instance);
  UNUSED(report_id);
  UNUSED(report_type);
  UNUSED(buffer);
  UNUSED(reqlen);
  return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id,
                           hid_report_type_t report_type, uint8_t const *buffer,
                           uint16_t bufsize)
{
  uint8_t leds = 0;

  if (ml_usb_x68000z_keyboard()) {
    /* TinyUSB removes the report ID from the 65-byte control transfer. */
    static const uint8_t offsets[] = {6, 7, 8, 9, 10, 12, 13};
    if (instance != ML_HID_ZKBD_FEATURE || report_id != ML_ZKBD_LED_REPORT_ID ||
        report_type != HID_REPORT_TYPE_FEATURE || bufsize != 64 || buffer[0] != 0xf8) {
      return;
    }
    for (size_t i = 0; i < sizeof(offsets); i++) {
      if (buffer[offsets[i]]) {
        leds |= 1u << i;
      }
    }
  } else {
    if (instance != ML_HID_KEYBOARD || report_type != HID_REPORT_TYPE_OUTPUT ||
        bufsize < 1) {
      return;
    }
    uint8_t report = buffer[bufsize - 1];
    if (report & HID_LED_KANA) {
      leds |= X68K_LED_KANA;
    }
    if (report & HID_LED_CAPS_LOCK) {
      leds |= X68K_LED_CAPS;
    }
  }

  taskENTER_CRITICAL();
  g_led_report = leds;
  g_led_pending = true;
  taskEXIT_CRITICAL();
}
