// 基板の情報（ファームウェアのメールボックスで聞く。os/board.h）
#include <string.h>
#include "../../board.h"
#include "../../drivers/mailbox.h"

bool board_ram(uint64_t *base, uint64_t *size)
{
    uint32_t b, s;
    if (!mailbox_get_arm_memory(&b, &s))
        return false;
    *base = b;
    *size = s;
    return true;
}

void board_cmdline(char *buf, size_t size)
{
    if (size)
        buf[0] = '\0';
    mailbox_get_cmdline(buf, size);
}

bool board_trial_boot_next(void)
{
    return mailbox_set_reboot_flags(1);     // Set reboot flags のビット 0（Linux の reboot "0 tryboot" と同じ）
}

void board_sensors(int32_t *temp_mc, uint32_t *arm_hz, uint32_t *throttled)
{
    uint32_t v;
    *temp_mc = mailbox_get_value(MBOX_TAG_GET_TEMPERATURE, 0, &v) ? (int32_t)v : 0;
    *arm_hz = mailbox_get_value(MBOX_TAG_GET_CLOCK_RATE_MEASURED, MBOX_CLOCK_ARM, &v) ? v : 0;
    *throttled = mailbox_get_value(MBOX_TAG_GET_THROTTLED, 0, &v) ? v : 0;
}
