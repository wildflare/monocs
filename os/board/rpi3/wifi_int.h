// Wi-Fi のドライバの中だけの宣言: wifi.c・wifi_chip.c・wifi_fw.c・wifi_bus.c・wifi_scan.c・wifi_join.c
// ほかの部分は wifi.h を読む

#pragma once

#include "../../kernel/spin.h"

#define SBSDIO_FUNC1_CHIPCLKCSR     0x1000E
#define SBSDIO_SB_ACCESS_2_4B_FLAG  0x08000
#define SBSDIO_ALP_AVAIL            0x40
#define SBSDIO_HT_AVAIL             0x80
#define F2_BLOCKSIZE                512
#define CHIPCOMMON_BASE             0x18000000U     // チップの番号（chipid）はこの先頭
#define PMU_MAX_TRANSITION_US       1000000
#define CORE_INTERNAL_MEM           0x80E   // SOCRAM
#define CORE_ARM_CM3                0x82A
// SDIO のコアのレジスタ（sdio.c の sdpcmd_regs）
#define SD_INTSTATUS                0x20

#define I_HMB_SW_MASK               0x000000F0
#define I_CHIPACTIVE                (1U << 29)

// チップの中のコア: 番号、版、レジスタとラッパーの番地
struct core { uint32_t id, rev, base, wrap; };

#define SDPCM_DATA_CHANNEL      2
#define BCDC_HEADER_LEN         4

// イベントの番号（fweh.h）
#define E_SET_SSID              0
#define E_JOIN                  1
#define E_AUTH                  3
#define E_DEAUTH                5
#define E_DEAUTH_IND            6
#define E_ASSOC                 7
#define E_DISASSOC              11
#define E_DISASSOC_IND          12
#define E_LINK                  16
#define E_PSK_SUP               46
#define E_IF                    54
#define E_ESCAN_RESULT          69

// ---- wifi.c ----
extern void (*wifi_rx_hook)(const uint8_t *frame, uint32_t len);
void wifi_flush_tx(void);

// ---- wifi_chip.c ----
bool wifi_set_window(uint32_t addr);
extern struct wifi_info wifi_chip_info;
extern uint32_t wifi_sdio_core;
extern uint8_t wifi_tx_seq, wifi_tx_max;
struct core *wifi_find_core(uint32_t id);
uint32_t wifi_rd(uint32_t addr);
void wifi_wr(uint32_t addr, uint32_t v);
void wifi_erom_scan(void);
bool wifi_core_is_up(struct core *c);
void wifi_core_reset(struct core *c, uint32_t prereset, uint32_t reset, uint32_t postreset);
void wifi_set_passive(void);
uint32_t wifi_socram_size(struct core *sr);
bool wifi_ram_rw(bool write, uint32_t addr, uint8_t *data, uint32_t size);
bool wifi_fail(const char *what);

// ---- wifi_bus.c ----
extern atomic_int wifi_bus_owner;
extern int wifi_bus_depth;
void wifi_bus_lock(void);
bool wifi_bus_trylock(void);
void wifi_bus_release(bool read_pending);
void wifi_bus_unlock(void);
void wifi_poll_rx(void);
bool wifi_send_frame(uint32_t chan, const uint8_t *data, uint32_t len, bool wait);

// ---- wifi_join.c ----
void wifi_handle_event(const uint8_t *d, uint32_t len);

// ---- wifi_scan.c ----
void wifi_scan_event(uint32_t status, const uint8_t *data, uint32_t len);   // スキャンの結果のイベント
void wifi_poll(void);           // 届いているものを読む（待つ間に。wifi_scan・wifi_connect）
