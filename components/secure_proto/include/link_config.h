#ifndef LINK_CONFIG_H
#define LINK_CONFIG_H

#include <stdint.h>

/*
 * CAU HINH CHUNG CHO CA 2 BOARD (Ground Station & UAV Simulator)
 * Dat chung trong 1 file de 2 mach luon dong bo kenh Wi-Fi, dia chi MAC va khoa AES.
 */

#define WIFI_CHANNEL        1     /* Ca 2 board phai cung kenh Wi-Fi */
#define MAC_ADDR_LEN        6     /* Dia chi MAC gom 6 byte */
#define MAX_PACKET_LEN      250   /* Gioi han toi da 1 goi ESP-NOW v1.0 */

/* Goi phan hoi 12 byte tu UAV -> GS de do RTT va nhan ket qua kiem tra */
#define LINK_ECHO_MAGIC_0   0xBB
#define LINK_ECHO_MAGIC_1   0x66
#define LINK_ECHO_LEN       12

/* Ground Station: ESP32-S3-N16R8 (COM8) -> 68:EE:8F:4C:57:94 */
#define GS_MAC_ADDR         { 0x68, 0xEE, 0x8F, 0x4C, 0x57, 0x94 }

/* UAV Simulator: ESP32-D0WD-V3 (COM5) -> 48:AF:F3:DB:AE:98 */
#define UAV_MAC_ADDR        { 0x48, 0xAF, 0xF3, 0xDB, 0xAE, 0x98 }

/*
 * Khoa bi mat dung chung 128-bit (Pre-Shared Key = 16 byte) cho AES-128-GCM.
 * Muon test truong hop "Sai khoa" (Wrong Key): chi can doi 1 byte bat ky o 1 trong 2 board.
 */
#define PROTO_AES_KEY_LEN   16
#define PROTO_AES_PSK_INIT  { \
    0x2B, 0x7E, 0x15, 0x16, 0x28, 0xAE, 0xD2, 0xA6, \
    0xAB, 0xF7, 0x15, 0x88, 0x09, 0xCF, 0x4F, 0x3C  \
}

#endif /* LINK_CONFIG_H */
