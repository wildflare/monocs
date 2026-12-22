// カーネル用のヒープの使用量（ファイルのキャッシュを除く）をバイトで出す: kheap NAME → 「NAME 使用量」
#include <stdio.h>
#include <monocs_sysstat.h>

int main(int argc, char **argv)
{
    static MonocsSysStat st;
    monocs_sysstat(&st);
    printf("%s %lld\n", argc > 1 ? argv[1] : "-", (long long)(st.kernel_in_use - st.file_cache));
    return 0;
}
