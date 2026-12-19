// btstack_config.h for Satura Bridge (ESP32 PAN WiFi Bridge)

#ifndef BTSTACK_CONFIG_H
#define BTSTACK_CONFIG_H

// Port related features
#define HAVE_ASSERT
#define HAVE_BTSTACK_STDIN
#define HAVE_EMBEDDED_TIME_MS
#define HAVE_FREERTOS_INCLUDE_PREFIX
#define HAVE_FREERTOS_TASK_NOTIFICATIONS
#define HAVE_MALLOC

// ESP32 has VHCI
#define ENABLE_HCI_CONTROLLER_TO_HOST_FLOW_CONTROL

// Logging
#define ENABLE_LOG_ERROR
#define ENABLE_LOG_INFO
#define ENABLE_PRINTF_HEXDUMP

// Classic Bluetooth only. BLE is deliberately NOT enabled: PAN does not use
// it, and leaving ENABLE_BLE out lets the controller give its BLE memory
// back (see hci_transport_esp32_vhci.c) and keeps the LE code out of the
// firmware. Re-enable it together with the BLE block at the end of this file
// and the src/ble + micro-ecc entries in btstack-esp32/CMakeLists.txt.
#define ENABLE_CLASSIC

// === CLASSIC (&#238;&#225;&#255;&#231;&#224;&#242;&#229;&#235;&#252;&#237;&#238; &#228;&#235;&#255; PAN) ===
#ifdef ENABLE_CLASSIC

// BNEP/PAN support
#define ENABLE_BNEP
#define ENABLE_L2CAP

// ACL buffer &#228;&#235;&#255; Ethernet frames &#226; BNEP (1500 + &#231;&#224;&#227;&#238;&#235;&#238;&#226;&#234;&#232;)
#define HCI_ACL_PAYLOAD_SIZE (1691 + 4)

#define HCI_HOST_ACL_PACKET_LEN 1024
#define HCI_HOST_ACL_PACKET_NUM 20
#define HCI_HOST_SCO_PACKET_LEN 60
#define HCI_HOST_SCO_PACKET_NUM 10

// хз
#define ENABLE_CLASSIC_LEGACY_CONNECTIONS_FOR_SCO_DEMOS

// Link keys: 16 paired phones are remembered. With 4, pairing a fifth phone
// silently evicted the key stored longest ago, even for a phone in daily use.
// Past 16 the same rule applies (oldest stored key goes first). Each key uses
// about three NVS entries.
#define NVM_NUM_LINK_KEYS 16

#endif

// === LE говно, без которого БТСтак как будто не работает норм ===
#ifdef ENABLE_BLE
#define ENABLE_ATT_DELAYED_RESPONSE
#define ENABLE_L2CAP_LE_CREDIT_BASED_FLOW_CONTROL_MODE
#define ENABLE_LE_CENTRAL
#define ENABLE_LE_DATA_LENGTH_EXTENSION
#define ENABLE_LE_PERIPHERAL
#define ENABLE_LE_SECURE_CONNECTIONS
#define ENABLE_MICRO_ECC_FOR_LE_SECURE_CONNECTIONS
#define NVM_NUM_DEVICE_DB_ENTRIES 8
#endif

#endif
