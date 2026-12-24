// 続けて落ちたパケットをすぐ送り直す（NewReno、RFC 6582。2026-12-24）
//
// lwIP は、同じ ACK が 3 回重なると落ちた 1 個をすぐ送り直すが、続けて 2 個以上落ちていると、2 個目からは時間切れ
// （約 0.5 秒。それも落ちると倍々）を待っていた。Wi-Fi で ssh の画面などがまれに 0.5〜3 秒止まる原因だった。送り直しの
// 後の ACK が、送り直しを始めたときに送ってあった所（recover）まで届いていなければ、その ACK の次も落ちている。
// lwIP は変えずに、届いたパケットを lwIP より先に見る口（tcp_api_hook_in）で気づき、lwIP が ACK を片付けた直後
// （tcp_loss_on_sent）に、次の 1 個を送り直しの列に入れる（送るのは、続く lwIP の tcp_output）。
// 状態は pcb の追加の引数に持つ: アプリが閉じた後も、残りを送り終わるまで効くように

#include "tcp_int.h"
#include "net_int.h"
#include "lwip/priv/tcp_priv.h"

uint64_t net_tcp_rexmits;           // 続けて落ちた分をすぐ送り直した数（usb コマンドの表示）

enum { X_FLAGS, X_RECOVER, X_SENT_TO, X_COUNT };     // tcp_ext_arg の番号
enum { F_RECOVERING = 1, F_PARTIAL = 2 };
_Static_assert(X_COUNT <= LWIP_TCP_PCB_NUM_EXT_ARGS);

static uint32_t x_get(struct tcp_pcb *pcb, int id) { return (uint32_t)(uintptr_t)tcp_ext_arg_get(pcb, (u8_t)id); }
static void x_set(struct tcp_pcb *pcb, int id, uint32_t v) { tcp_ext_arg_set(pcb, (u8_t)id, (void *)(uintptr_t)v); }

err_t tcp_loss_on_sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
    (void)arg, (void)len;
    uint32_t f = x_get(pcb, X_FLAGS);
    if (f & F_PARTIAL) {
        x_set(pcb, X_FLAGS, f & ~(uint32_t)F_PARTIAL);
        // 送り直しの間だという印（lwIP が ACK で外した）を戻す: 前に送った分への重なった ACK で、同じものをまた
        // 送り直して窓を縮めないように
        if (pcb->unacked && tcp_rexmit(pcb) == ERR_OK) {
            tcp_set_flags(pcb, TF_INFR);
            net_tcp_rexmits++;
        }
    }
    return ERR_OK;
}

// LWIP_HOOK_TCP_INPACKET_PCB（os/net/port/lwipopts.h）。番号はもう、この機械の並びに直してある
int tcp_api_hook_in(struct tcp_pcb *pcb, const struct tcp_hdr *hdr)
{
    if (pcb->state < ESTABLISHED || pcb->state == TIME_WAIT || pcb->sent != tcp_loss_on_sent)
        return ERR_OK;
    uint32_t f = x_get(pcb, X_FLAGS), old = f;
    if (pcb->flags & TF_RTO) {
        f = 0;                          // 時間切れの送り直し（lwIP が全部を順に送る）
    } else if ((pcb->flags & TF_INFR) && !(f & F_RECOVERING)) {
        f |= F_RECOVERING;              // 送り直しを始めた（前のパケットで、3 回目の ACK が届いた）ときに送ってあった所
        x_set(pcb, X_RECOVER, x_get(pcb, X_SENT_TO));
    }
    if ((f & F_RECOVERING) && (TCPH_FLAGS(hdr) & TCP_ACK) && TCP_SEQ_BETWEEN(hdr->ackno, pcb->lastack + 1, pcb->snd_nxt))
        f = TCP_SEQ_LT(hdr->ackno, x_get(pcb, X_RECOVER)) ? F_RECOVERING | F_PARTIAL : 0;
    if (f != old)
        x_set(pcb, X_FLAGS, f);
    x_set(pcb, X_SENT_TO, pcb->snd_nxt);
    return ERR_OK;
}
