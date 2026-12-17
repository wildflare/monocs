// iconv の試験。Linux（glibc）と Monocs で同じ出力になること（tools/test/iconv/run.sh）
#include <errno.h>
#include <iconv.h>
#include <stdio.h>
#include <string.h>

static void hex(const char *p, size_t n)
{
    for (size_t i = 0; i < n; i++)
        printf("%02x", (unsigned char)p[i]);
}

// from → to に in を変換し、結果・戻り値・errno・残りを出す
static void conv(const char *to, const char *from, const char *in, size_t inlen, size_t outsize)
{
    iconv_t cd = iconv_open(to, from);
    printf("%s <- %s: ", to, from);
    if (cd == (iconv_t)-1) {
        printf("open failed (%s)\n", errno == EINVAL ? "EINVAL" : "other");
        return;
    }
    char out[512];
    char *ip = (char *)in, *op = out;
    size_t il = inlen, ol = outsize < sizeof out ? outsize : sizeof out;
    errno = 0;
    size_t r = iconv(cd, &ip, &il, &op, &ol);
    int e = errno;
    // 状態を持つ符号（ISO-2022-JP など）の終わり
    if (r != (size_t)-1)
        iconv(cd, NULL, NULL, &op, &ol);
    hex(out, (size_t)(op - out));
    if (r == (size_t)-1)
        printf(" r=-1 %s", e == EILSEQ ? "EILSEQ" : e == EINVAL ? "EINVAL" : e == E2BIG ? "E2BIG" : "other");
    else
        printf(" r=%zu", r);
    printf(" left=%zu\n", il);
    iconv_close(cd);
}

#define S(s) s, sizeof(s) - 1

int main(void)
{
    const char ja[] = "日本語のテキスト、ｶﾅ。ABC~\\";
    const char *codes[] = { "SHIFT_JIS", "SJIS", "EUC-JP", "EUCJP", "ISO-2022-JP",
                            "UTF-16LE", "UTF-16BE", "UCS-2LE", "UCS-4BE", "UTF-32LE", "UTF-8" };
    for (size_t i = 0; i < sizeof codes / sizeof *codes; i++)
        conv(codes[i], "UTF-8", S(ja), 512);
    // 往復
    const char *rt[] = { "SHIFT_JIS", "EUC-JP", "UTF-16LE", "UTF-32BE" };
    for (size_t i = 0; i < sizeof rt / sizeof *rt; i++) {
        iconv_t cd = iconv_open(rt[i], "UTF-8"), back = iconv_open("UTF-8", rt[i]);
        char mid[256], fin[256], *ip = (char *)ja, *op = mid;
        size_t il = sizeof ja - 1, ol = sizeof mid;
        iconv(cd, &ip, &il, &op, &ol);
        size_t ml = (size_t)(op - mid);
        ip = mid; il = ml; op = fin; ol = sizeof fin;
        iconv(back, &ip, &il, &op, &ol);
        printf("roundtrip %s: %s\n", rt[i], (size_t)(op - fin) == sizeof ja - 1 && !memcmp(fin, ja, sizeof ja - 1) ? "same" : "DIFF");
        iconv_close(cd); iconv_close(back);
    }
    // ヨーロッパの 1 バイトの符号
    const char eu[] = "café €5 Ωmega";
    const char *eus[] = { "ISO-8859-1", "LATIN1", "ISO-8859-15", "ISO-8859-7", "WINDOWS-1252", "CP1252", "ASCII", "US-ASCII" };
    for (size_t i = 0; i < sizeof eus / sizeof *eus; i++)
        conv(eus[i], "UTF-8", S(eu), 512);
    conv("UTF-8", "ISO-8859-1", S("caf\xe9 \xa0\xff"), 512);
    conv("UTF-8", "WINDOWS-1252", S("\x80\x93q\x94"), 512);
    conv("UTF-8", "SHIFT_JIS", S("\x93\xfa\x96\x7b\x8c\xea"), 512);
    conv("UTF-8", "EUC-JP", S("\xc6\xfc\xcb\xdc\xb8\xec"), 512);
    conv("UTF-8", "ISO-2022-JP", S("a\x1b$BF|K\\\x38\x6c\x1b(Bz"), 512);
    // 誤り: 不正な列・途中で切れた列・出力が足りない・名前がない
    conv("UTF-16LE", "UTF-8", S("ab\xff" "cd"), 512);
    conv("UTF-16LE", "UTF-8", S("ab\xe6\x97"), 512);
    conv("UTF-16LE", "UTF-8", S("abcdef"), 5);
    conv("SHIFT_JIS", "UTF-8", S("a\xf0\x9f\x98\x80" "b"), 512);
    conv("NO-SUCH-CODE", "UTF-8", S("a"), 512);
    conv("UTF-8", "NO-SUCH-CODE", S("a"), 512);
    // 大文字・小文字
    conv("utf-16le", "utf-8", S("x"), 512);
    conv("shift_jis", "utf8", S("\xe3\x81\x82"), 512);
    return 0;
}
