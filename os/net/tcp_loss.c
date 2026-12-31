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
#include "lwip/sys.h"

uint64_t net_tcp_probes;            // 終わりの 1 個が落ちたとみて、早めに送り直した数
uint64_t net_tcp_again;             // 送り直した 1 個がまた落ちたとみて、もう一度送り直した数
uint64_t net_tcp_rexmits;           // 続けて落ちた分をすぐ送り直した数（usb コマンドの表示）

enum { X_FLAGS, X_RECOVER, X_SENT_TO, X_STALLED, X_ACKED, X_NEXT, X_QUIET, X_PROBES,
       X_RTSEQ, X_RTAT, X_SRTT, X_BURST, X_COUNT };     // tcp_ext_arg の番号
enum { F_RECOVERING = 1, F_PARTIAL = 2, F_HOLE = 4 };       // F_HOLE: 今の抜けを送り直した時刻を X_QUIET に覚えた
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
        // 続きもまとめて落ちていることが多い。1 個ずつだと、相手が ACK を遅らせる分（1 個ごとに約 40ms）待つので、
        // 2・4・8 個…と増やす（実機の Wi-Fi で、8 個に 0.38 秒かかっていた）。もう届いていたものは、むだになるだけ
        uint32_t n = LWIP_MIN(x_get(pcb, X_BURST) * 2, 16);
        x_set(pcb, X_BURST, n);
        while (n-- && pcb->unacked && TCP_SEQ_LT(lwip_ntohl(pcb->unacked->tcphdr->seqno), x_get(pcb, X_RECOVER)) &&
               tcp_rexmit(pcb) == ERR_OK) {
            tcp_set_flags(pcb, TF_INFR);
            net_tcp_rexmits++;
        }
        pcb->nrtx = LWIP_MIN(pcb->nrtx, 1);     // 何個送っても、送り直しは 1 回（時間切れの待ちを延ばさない）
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

// ひとまとまりの終わりの 1 個が落ちたとき（2026-12-30。RFC 8985 の Tail Loss Probe と同じ考え）。
// 途中が落ちれば、後に続くものへの ACK が重なるので、約 10ms で送り直せる。終わりが落ちると、相手は落ちたことを
// 知らないので、時間切れ（0.2〜1.5 秒）まで両方が黙っていた。「頼む → 返事」を繰り返す HTTP で目立つ（postty の画面が
// 止まった）。ACK も新しく送るものもないまま、往復の 2 倍 + 60ms（相手が ACK を遅らせる分）たったら、いちばん古いものを
// 送り直す。7 回まで、同じ間隔で（電波が 0.2〜0.5 秒途切れることがあり、倍々に延ばすと、戻った後も黙っている）。その後は、
// もとの時間切れに任せる。窓は縮めない（むだでも、小さな 1 個だけ）。
// 初めの 1 個だけが届き、続きも落ちていれば、続けて落ちたときの道（F_PARTIAL）で残りも送り直す。
// 続けて落ちた分を送り直している間（TF_INFR）も、時間切れの後の送り直しの間（TF_RTO）も止めない: 送り直した 1 個が
// また落ちると、ほかに気づく道がない
//
// 送り直した 1 個がまた落ちたとき（2026-12-31。RFC 8985 の RACK と同じ考え）。相手は、抜けの後ろが届くたびに同じ ACK を
// 返すので（dupacks）、抜けの後ろが届いていることはわかる。その間も新しいデータを送り続けるので、「新しく送るものも
// ない」を待つと、窓を使い切るまで（約 50ms）と上の待ちで、0.11〜0.16 秒止まっていた（Pi 5 で取ったパケットで、postty の
// 画面の途切れの大きな部分）。抜けの後ろが届いているとわかっている間は、新しく送っても数え直さず、往復の 1.25 倍 + 20ms
// で送り直す。それも 2 回まで（電波が途切れているときに、6 回を早く使い切らないように）
//
// ひとまとまりの終わり近くが落ちて、後ろに 1〜2 個しか届かないと、同じ ACK が 3 回に足りず、すぐの送り直しが始まらない
// （RFC 5827 の Early Retransmit と同じ所）。同じ ACK が 1 回でも来ていれば、相手は ACK を遅らせていないので、新しく
// 送るものがなくなってからの待ちを、同じく往復の 1.25 倍 + 20ms にする（実機の Wi-Fi で、残った遅い例のほとんど）
//
// 初めの 2 回は、さらに早く（2026-12-31。実機の側で取った記録では、Windows のブラウザへの 90ms 以上の途切れ 250 回のうち
// 241 回が、何の ACK もないまま約 100ms 待ち、1 個だけの送り直しへの ACK がまた約 50ms 遅れる形だった）: 2 個以上送って
// あれば、相手は ACK を遅らせないので往復の 2 倍 + 10ms（RFC 8985 も、2 個以上なら遅れの分を足さない）。1 個だけなら
// + 25ms（ただ ACK を遅らせている相手にも送ることがあるが、小さな 1 個で、相手はすぐ ACK を返す）。送り直しは 2 個
// まとめて: 1 個だけだと、相手が ACK を遅らせる
enum { PROBE_MS = 60, PROBES = 7, AGAIN_MS = 20, AGAINS = 2, MANY_MS = 10, ONE_MS = 25 };

// 往復の時間（ミリ秒の 8 倍。0 = まだ測っていない）。lwIP のもの（sa）は 100ms の刻みで、数 ms の往復でも約 100ms に
// なるので使えない。lwIP が測っている 1 個（rttest・rtseq）を借りる: 10ms ごとのタイマーが見つけた時刻から、ACK まで。
// タイマーが見つける前に ACK が来たら、10ms より短い
static void measure_rtt(struct tcp_pcb *pcb, uint32_t ackno)
{
    if (!pcb->rttest || !TCP_SEQ_LT(pcb->rtseq, ackno))
        return;
    uint32_t ms = 5, s = x_get(pcb, X_SRTT);
    if (x_get(pcb, X_RTAT) && x_get(pcb, X_RTSEQ) == pcb->rtseq)
        ms += sys_now() - x_get(pcb, X_RTAT);
    x_set(pcb, X_SRTT, s ? s - s / 8 + ms : ms * 8);
}

static void tail_probe(struct tcp_pcb *pcb)
{
    uint32_t now = sys_now(), acked = x_get(pcb, X_ACKED);
    if (pcb->rttest && (x_get(pcb, X_RTSEQ) != pcb->rtseq || !x_get(pcb, X_RTAT))) {
        x_set(pcb, X_RTSEQ, pcb->rtseq);
        x_set(pcb, X_RTAT, LWIP_MAX(now, 1));
    }
    uint32_t n = x_get(pcb, X_PROBES), srtt = x_get(pcb, X_SRTT) ? x_get(pcb, X_SRTT) / 8 : 100;    // まだ測っていなければ、仮に 100ms
    bool known = pcb->dupacks && n < AGAINS, hole = known && (pcb->flags & TF_INFR);
    if (hole && !(x_get(pcb, X_FLAGS) & F_HOLE)) {      // 送り直したのを見つけた。ここから数える
        x_set(pcb, X_FLAGS, x_get(pcb, X_FLAGS) | F_HOLE);
        x_set(pcb, X_QUIET, now);
    }
    if (acked != pcb->lastack || (x_get(pcb, X_NEXT) != pcb->snd_nxt && !hole) || !pcb->unacked) {
        if (acked != pcb->lastack || !pcb->unacked)
            x_set(pcb, X_PROBES, 0);
        if (acked != pcb->lastack)
            x_set(pcb, X_FLAGS, x_get(pcb, X_FLAGS) & ~(uint32_t)F_HOLE);
        x_set(pcb, X_ACKED, pcb->lastack);
        x_set(pcb, X_NEXT, pcb->snd_nxt);
        x_set(pcb, X_QUIET, now);
        return;
    }
    bool many = pcb->snd_nxt - pcb->lastack > pcb->mss;
    uint32_t wait = known ? srtt * 5 / 4 + AGAIN_MS : 2 * srtt + (n >= AGAINS ? PROBE_MS : many ? MANY_MS : ONE_MS);
    if (n >= PROBES || now - x_get(pcb, X_QUIET) < wait)
        return;
    x_set(pcb, X_QUIET, now);
    if (tcp_rexmit(pcb) != ERR_OK)
        return;                         // まだドライバの待ち行列にある（送り出せていない）
    if (!known && pcb->unacked && tcp_rexmit(pcb) == ERR_OK)
        pcb->nrtx--;                    // 2 個で、送り直しは 1 回
    x_set(pcb, X_PROBES, n + 1);
    if (hole) {                         // 続けて落ちた分の道（どこまで・何個ずつ）は、始めたときのまま
        net_tcp_again++;
        tcp_output(pcb);
        return;
    }
    x_set(pcb, X_RECOVER, pcb->snd_nxt);
    x_set(pcb, X_FLAGS, F_RECOVERING);
    x_set(pcb, X_BURST, 1);
    net_tcp_probes++;
    tcp_output(pcb);
}

void tcp_loss_timer(void)
{
    for (struct tcp_pcb *pcb = tcp_active_pcbs; pcb; pcb = pcb->next) {
        if (pcb->state < ESTABLISHED || pcb->sent != tcp_loss_on_sent)
            continue;
        tail_probe(pcb);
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
    if (TCPH_FLAGS(hdr) & TCP_ACK)
        measure_rtt(pcb, hdr->ackno);
    uint32_t f = x_get(pcb, X_FLAGS), old = f;
    if (pcb->flags & TF_RTO) {
        f = 0;                          // 時間切れの送り直し（lwIP が全部を順に送る）
    } else if ((pcb->flags & TF_INFR) && !(f & F_RECOVERING)) {
        f |= F_RECOVERING;              // 送り直しを始めた（前のパケットで、3 回目の ACK が届いた）ときに送ってあった所
        x_set(pcb, X_RECOVER, x_get(pcb, X_SENT_TO));
        x_set(pcb, X_BURST, 1);
    }
    if ((f & F_RECOVERING) && (TCPH_FLAGS(hdr) & TCP_ACK) && TCP_SEQ_BETWEEN(hdr->ackno, pcb->lastack + 1, pcb->snd_nxt))
        f = TCP_SEQ_LT(hdr->ackno, x_get(pcb, X_RECOVER)) ? f | F_PARTIAL : 0;
    if (f != old)
        x_set(pcb, X_FLAGS, f);
    x_set(pcb, X_SENT_TO, pcb->snd_nxt);
    return ERR_OK;
}
