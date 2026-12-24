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

enum { X_FLAGS, X_RECOVER, X_SENT_TO, X_STALLED, X_COUNT };     // tcp_ext_arg の番号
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

// 時間切れの待ちを延ばしすぎない（2026-12-25。10ms ごとに、net_lock の中で）。
// 電波が 0.5〜1 秒途切れると、lwIP は待ちを倍々に延ばす（0.4 → 0.8 → 1.6 秒…）ので、電波が戻った後も次の時間切れまで
// 黙っていて、短い途切れが何秒もの止まりになった（実機で、ping が戻ってから 3 秒以上）。
//   初めの 6 回: 倍にしない（Linux の tcp_thin_linear_timeouts と同じ回数と考え）
//   その後: 途切れてからの時間の半分まで（途切れが長いほど、間をあける。戻るのは、途切れた長さの 1.5 倍までに）
// lwIP は 12 回（TCP_MAXRTX。増やせない）で諦めるので、初めの 2 分は回数を進めない（諦めるのは、前と同じくらいの約 5 分）。
// 遅れて届いた 1 個の ACK でも、往復のばらつき（sv）が跳ね上がって待ちが数秒になるので、もとの待ちも、平均の往復（sa）の
// 2 倍か 1 秒の長いほうまでにする
enum { LINEAR_TIMEOUTS = 6, RTO_CAP = 1000 / TCP_SLOW_INTERVAL, PATIENCE = 120 * 1000 / TCP_SLOW_INTERVAL };

void tcp_loss_timer(void)
{
    for (struct tcp_pcb *pcb = tcp_active_pcbs; pcb; pcb = pcb->next) {
        if (pcb->state < ESTABLISHED || pcb->sent != tcp_loss_on_sent)
            continue;
        uint32_t since = x_get(pcb, X_STALLED);         // 時間切れが始まった時刻（tcp_ticks。0 = 止まっていない）
        if ((pcb->nrtx != 0) != (since != 0))
            x_set(pcb, X_STALLED, since = pcb->nrtx ? LWIP_MAX(tcp_ticks, 1) : 0);
        if (pcb->rtime < 0)
            continue;                                   // 待っていない（返事待ちのものがない・窓が 0）
        int srtt = pcb->sa >> 3, rto = LWIP_MIN(srtt + pcb->sv, LWIP_MAX(2 * srtt, RTO_CAP));
        if (pcb->nrtx > LINEAR_TIMEOUTS) {
            uint32_t stalled = tcp_ticks - since;
            rto = LWIP_MAX(LWIP_MAX(rto, RTO_CAP), (int)LWIP_MIN(stalled / 2, 0x7FFF));
            if (stalled < PATIENCE)
                pcb->nrtx = LINEAR_TIMEOUTS + 1;
        }
        if (pcb->rto > rto)
            pcb->rto = (s16_t)rto;
    }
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
