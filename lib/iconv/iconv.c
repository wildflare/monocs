// iconv（POSIX。-liconv）。2026-12-18。2026-12-26 にカーネルから出した（使うプログラムがなく、表が約 77KB あるため）。glibc と同じ動き（名前と別名、誤りのときの位置と errno、BOM、ISO-2022-JP）。
// picolibc の iconv は使わない（名前の多く（SJIS・UTF-16LE・WINDOWS-1252 など）を受け付けず、ISO-2022-JP がなく、
// 誤りのときの残りの数も glibc と違った）。
// 符号: Unicode の仲間（UTF-8・UTF-16・UCS-2・UTF-32・UCS-4・WCHAR_T・UNICODE）、ASCII、ISO-8859-1〜16（12 を
// 除く）、CP1250〜1254・1256・1257、KOI8-R・U、IBM437・850・866、SJIS・CP932・EUC-JP・ISO-2022-JP。
// 表と別名は iconv_table.h（tools/gen_iconv.c が glibc から作る）。glibc と比べる: tools/libc/test_iconv.sh。
// glibc と違うところ: //TRANSLIT は書けない文字を「?」にするだけ（glibc はロケールの表で「€」を「EUR」などに）。
// 中国語・韓国語の符号、CP1255・CP1258（glibc では文字を組み合わせる）、UTF-7 はない。
#include <errno.h>
#include "iconv.h"
#include <stdlib.h>
#include <string.h>
#include "iconv_int.h"

// ---- POSIX の関数 ----
iconv_t iconv_open(const char *tocode, const char *fromcode)
{
    uint8_t ignore = 0, translit = 0, dummy = 0;
    int to = tocode ? ic_parse_name(tocode, &ignore, &translit) : -1;
    int from = fromcode ? ic_parse_name(fromcode, &ignore, &dummy) : -1;
    if (to < 0 || from < 0 || (to == C_WCHAR && from == C_WCHAR)) {     // glibc も WCHAR_T どうしは開けない
        errno = EINVAL;
        return (iconv_t)-1;
    }
    struct ic *cd = calloc(1, sizeof *cd);
    if (!cd)
        return (iconv_t)-1;
    cd->from = (uint8_t)from;
    cd->to = (uint8_t)to;
    cd->ignore = ignore;
    cd->translit = translit;
    if ((to >= IC_NUNI || to == C_2022JP) && !ic_build_rev(cd)) {
        free(cd);
        errno = ENOMEM;
        return (iconv_t)-1;
    }
    return (iconv_t)cd;
}

int iconv_close(iconv_t h)
{
    struct ic *cd = (struct ic *)h;
    if (!cd || h == (iconv_t)-1) {
        errno = EBADF;
        return -1;
    }
    free(cd->rev);
    free(cd);
    return 0;
}

// 初めの状態に戻す。書く先があれば、戻すための列（ISO-2022-JP の ESC ( B）を書く
static size_t reset_state(struct ic *cd, char **outbuf, size_t *outleft)
{
    if (outbuf && *outbuf && cd->to == C_2022JP && cd->enc_set != SET_ASCII) {
        if (*outleft < 3) {
            errno = E2BIG;
            return (size_t)-1;
        }
        memcpy(*outbuf, "\x1b(B", 3);
        *outbuf += 3;
        *outleft -= 3;
    }
    cd->dec_checked = cd->enc_bom = 0;
    cd->dec_set = cd->enc_set = SET_ASCII;
    return 0;
}

size_t iconv(iconv_t h, char **restrict inbuf, size_t *restrict inleft, char **restrict outbuf, size_t *restrict outleft)
{
    struct ic *cd = (struct ic *)h;
    if (!cd || h == (iconv_t)-1) {
        errno = EBADF;
        return (size_t)-1;
    }
    if (!inbuf || !*inbuf) {
        return reset_state(cd, outbuf, outleft);
    }
    const uint8_t *in = (const uint8_t *)*inbuf;
    size_t il = *inleft;
    uint8_t *out = (uint8_t *)*outbuf;
    size_t ol = *outleft;
    size_t irreversible = 0;
    int err = 0;
    bool skipped = false;
    // glibc は 2 段（読む → 中の形 → 書く）で変換し、2 段目で止まると、入力の位置は「2 段目が受け取った最後の
    // 文字の後」になる。そのため、書けなかった（誤り・出力がいっぱい）ときは、最後に書けた（か //IGNORE で
    // 飛ばした）文字の後まで戻る。その間のエスケープの列も読まなかったことにする（BOM は 1 段目で読み終える）
    const uint8_t *ok_in = in;
    size_t ok_il = il;
    uint8_t ok_set = cd->dec_set, ok_checked = cd->dec_checked;
#define ROLLBACK(e) do { err = (e); in = ok_in; il = ok_il; cd->dec_set = ok_set; cd->dec_checked = ok_checked; } while (0)
#define COMMIT() do { ok_in = in; ok_il = il; ok_set = cd->dec_set; ok_checked = cd->dec_checked; } while (0)
    bool bom_out = cd->to == C_UTF16 || cd->to == C_UNICODE || cd->to == C_UTF32;
    while (il > 0) {
        uint32_t u = 0;
        bool bom_in = (cd->from == C_UTF16 || cd->from == C_UNICODE || cd->from == C_UTF32) && !cd->dec_checked;
        if (cd->to == C_WCHAR && ol < 4 && !bom_in) {
            // WCHAR_T へは glibc も 1 段で変換し、読む前に出力の空きを調べる（エスケープの列だけが残っていても）
            err = E2BIG;
            break;
        }
        cd->nochar = 0;
        int r = ic_decode(cd, in, il, &u);
        if (r == -2) {
            err = EINVAL;
            break;
        }
        if (r == -1) {
            if (cd->ignore) {
                in++;
                il--;
                skipped = true;
                COMMIT();
                continue;
            }
            err = EILSEQ;
            break;
        }
        in += r;
        il -= (size_t)r;
        if (cd->nochar) {
            if (cd->nochar == 2)
                COMMIT();
            continue;
        }
        // BOM を書く符号は、初めの文字の前に書く（後の文字が書けなくても）
        if (bom_out && !cd->enc_bom) {
            size_t bl = cd->to == C_UTF32 ? 4 : 2;
            if (ol < bl) {
                ROLLBACK(E2BIG);
                break;
            }
            memcpy(out, cd->to == C_UTF32 ? "\xff\xfe\0\0" : "\xff\xfe", bl);
            out += bl;
            ol -= bl;
            cd->enc_bom = 1;
        }
        if (ol < ic_need_out(cd, u)) {
            ROLLBACK(E2BIG);
            break;
        }
        uint8_t tmp[16];
        uint8_t save_set = cd->enc_set;
        int n = ic_encode(cd, u, tmp);
        if (n < 0 && u >= 0xE0000 && u <= 0xE007F && cd->to != C_2022JP) {
            // 言語タグ（U+E0000〜E007F）は、書けない符号では黙って捨てる（glibc と同じ。ISO-2022-JP は誤り）
            COMMIT();
            continue;
        }
        if (n < 0 && cd->translit) {
            n = ic_encode(cd, '?', tmp);
            if (n >= 0)
                irreversible++;
        }
        if (n < 0) {
            if (cd->ignore) {
                skipped = true;
                COMMIT();
                continue;
            }
            ROLLBACK(EILSEQ);
            break;
        }
        if ((size_t)n > ol) {
            // ISO-2022-JP は、切り替えのエスケープの列だけ先に書いてから止まる（glibc と同じ）
            if (cd->to == C_2022JP && tmp[0] == 0x1B && ol >= 3) {
                memcpy(out, tmp, 3);
                out += 3;
                ol -= 3;
            } else
                cd->enc_set = save_set;
            ROLLBACK(E2BIG);
            break;
        }
        memcpy(out, tmp, (size_t)n);
        out += n;
        ol -= (size_t)n;
        COMMIT();
    }
#undef ROLLBACK
#undef COMMIT
    *inbuf = (char *)in;
    *inleft = il;
    *outbuf = (char *)out;
    *outleft = ol;
    if (!err && skipped)
        err = EILSEQ;
    if (err) {
        errno = err;
        return (size_t)-1;
    }
    return irreversible;
}
