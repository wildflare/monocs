// telnet サーバー（ポート 23）: シェルのコンソールを telnet でも使えるようにする。サービスとして動く
// （カーネルの外のプログラム。svc start /services/telnetd.c、起動時は /services.txt。os/kernel/svc.c）。
// コンソールの写し（monocs_console_*。os/kernel/contap.c）で、コンソールに出た文字を受け取り、
// 打った文字をシェルに渡す。出力は UART・USB・telnet のすべてに出る。画面につながるのは同時に 1 つまでで、使われている
// ときにつなぐと、引き継ぐかを聞く（相手が telnet でも ssh でも。2027-01-01 までは、telnet どうしは断っていた）。
//
// 出典: RFC 854（TELNET）、RFC 857（ECHO）、RFC 858（SUPPRESS-GO-AHEAD）、RFC 1073（NAWS: 画面の大きさ）、
//       RFC 1184（Enter は CR LF か CR NUL で届く）
// つないだときに、こちらが文字を表示し返す（WILL ECHO）、Go Ahead を使わない（WILL SGA）を伝えて、
// クライアントを 1 文字ずつ送る形にし、画面の大きさを知らせてもらう（DO NAWS）。
//
// 守り: USB から届いた接続（ケーブルの先の Pi 5）は、今までどおりすぐシェル。内蔵 Wi-Fi から届いた接続は、
// Linux の login のようにユーザー名とパスワードを聞く（/etc/htdigest。passwd コマンドで作る。monocs_auth.h）。
// パスワードがなければ断る。1 回の接続で 3 回まで、続けて 5 回まちがえたら 30 秒は Wi-Fi からの接続を断る。
// telnet は暗号化しないので、打ったパスワードも、その後の画面も、家の Wi-Fi の中をそのまま流れる。
#include <stdio.h>
#include <string.h>
#include <monocs.h>
#include <monocs_auth.h>


#define PORT        23

#define IAC         255
#define DONT        254
#define DO          253
#define WONT        252
#define WILL        251
#define SB          250
#define BRK         243
#define IP          244
#define SE          240
#define OPT_ECHO    1
#define OPT_SGA     3
#define OPT_NAWS    31

static int listener = -1;

// ログイン（Wi-Fi から届いた接続だけ）
#define LOGIN_TRIES     3           // 1 回の接続でまちがえてよい回数
#define MAX_FAILS       5           // 続けてまちがえてよい回数（接続をまたいで）
#define LOCK_US         30000000ULL
#define FAIL_DELAY_US   1500000ULL  // まちがえた後、次を聞くまで
#define LOGIN_IDLE_US   60000000ULL // ログインの途中で何も打たれなければ閉じる
enum { L_SHELL, L_USER, L_PASS, L_DELAY, L_ASK };
static int fails;                   // 続けてまちがえた回数（接続をまたいで数える）
static uint64_t locked_until;

// 1 つの接続。コンソールにつながる（L_SHELL）のは 1 つだけで、ほかはログインの途中か、引き継ぐかを聞いているもの
#define SESSIONS    3
typedef struct {
    int h;                      // TCP の接続。-1: 空き
    int login_state;            // L_SHELL: ログイン済み（コンソールにつながっている）。L_ASK: 画面を引き継ぐかを聞いている
    unsigned con_gen;           // 写しを開いた・引き継いだときの世代（変わったら、ほかの接続に引き継がれた）
    uint64_t eat_enter_until;   // 引き継ぐかの答え（y）の後に押された Enter を、この時刻まではアプリに渡さない
    char login_user[64], login_pass[128];
    int login_len, login_tries;
    uint64_t login_until;
    bool closing;               // シェルで exit が打たれた
    int naws_cols, naws_rows;   // ログインの途中で届いた画面の大きさ（シェルにつないだときに伝える）
    // 受信の途中（RFC 854 のコマンド）
    int rx_state, rx_cmd;
    unsigned char sb_buf[16];
    int sb_len;
    // シェルの受信バッファに入りきらない入力（pump_input）
    char pend[64 * 1024];
    int pend_len;
    unsigned pend_flushes;
    // 送るもの（まだ送れていない分）。コンソールの写しを IAC を 2 重にして入れる
    unsigned char out[8192];
    int out_len, out_pos;
} Session;
static Session sessions[SESSIONS];
static Session *S = &sessions[0];   // 今扱っている接続（service_poll が切り替える）

static void send_now(const void *p, int n)
{
    monocs_tcp_send(S->h, p, n, 1000);
}

static void send_cmd(int cmd, int opt)
{
    unsigned char b[3] = { IAC, (unsigned char)cmd, (unsigned char)opt };
    send_now(b, 3);
}

// ---- 受信（RFC 854 のコマンドを取り除き、文字をシェルに渡す） ----

enum { S_DATA, S_CR, S_IAC, S_OPT, S_SB, S_SB_IAC };

// 相手からの WILL・WONT・DO・DONT
static void negotiate(int cmd, int opt)
{
    if (cmd == DO && opt != OPT_ECHO && opt != OPT_SGA)
        send_cmd(WONT, opt);    // こちらに頼む: ECHO と SGA は引き受けている。ほかは断る
    else if (cmd == WILL && opt != OPT_NAWS && opt != OPT_SGA)
        send_cmd(DONT, opt);    // 相手がやると言う: NAWS と SGA は頼んだもの。ほかは断る
}

static void subnegotiation(void)
{
    // NAWS: 桁（2 バイト）、行（2 バイト）。ビッグエンディアン
    if (S->sb_len == 5 && S->sb_buf[0] == OPT_NAWS) {
        S->naws_rows = S->sb_buf[3] << 8 | S->sb_buf[4];
        S->naws_cols = S->sb_buf[1] << 8 | S->sb_buf[2];
        if (S->login_state == L_SHELL)
            monocs_console_set_size(S->naws_rows, S->naws_cols);
    }
}

static void end_session(void);
static bool open_shell(void);
static void attach_shell(bool takeover);

static void say(const char *s)
{
    send_now(s, (int)strlen(s));
}

// ログインの途中に届いた文字（1 行ずつ: ユーザー名は表示し返す、パスワードは表示しない）
static void login_input(const char *p, int n)
{
    for (int i = 0; i < n && S->h >= 0 && S->login_state != L_SHELL; i++) {
        char c = p[i];
        if (S->login_state == L_DELAY)
            continue;       // まちがえた後の待ちの間に打たれたものは捨てる
        if (S->login_state == L_ASK) {
            if (c == 'y' || c == 'Y') {
                say("y\r\n");
                if (monocs_console_open() != 0)    // その間に空いていれば、ふつうに開く
                    monocs_console_takeover();
                attach_shell(true);
                // [y/N] に y と Enter で答える人が多い。その Enter が動いているアプリ（fd など）に届かないように
                S->eat_enter_until = timer_now_us() + 2000000;
                for (i++; i < n && (p[i] == '\r' || p[i] == '\n' || p[i] == 0); i++)
                    S->eat_enter_until = 0;
            } else {
                say("\r\n");
                end_session();
            }
            return;
        }
        char *buf = S->login_state == L_USER ? S->login_user : S->login_pass;
        int size = S->login_state == L_USER ? (int)sizeof S->login_user : (int)sizeof S->login_pass;
        S->login_until = timer_now_us() + LOGIN_IDLE_US;
        if (c == 0x03 || c == 0x04) {       // Ctrl-C・Ctrl-D: やめる
            end_session();
        } else if (c == 0x7f || c == 0x08) {
            if (S->login_len > 0) {
                S->login_len--;
                if (S->login_state == L_USER)
                    say("\b \b");
            }
        } else if (c == '\r') {
            buf[S->login_len] = 0;
            S->login_len = 0;
            say("\r\n");
            if (S->login_state == L_USER) {
                S->login_state = L_PASS;
                say("Password: ");
                continue;
            }
            char user[64], ha1[33], typed[33];
            bool ok = monocs_auth_load(user, ha1);
            monocs_auth_ha1(S->login_user, S->login_pass, typed);
            memset(S->login_pass, 0, sizeof S->login_pass);
            ok = ok && timer_now_us() >= locked_until && (monocs_auth_equal(S->login_user, user) & monocs_auth_equal(typed, ha1));
            if (ok) {
                fails = 0;
                if (!open_shell())
                    return;
            } else {
                if (++fails >= MAX_FAILS) {
                    fails = 0;
                    locked_until = timer_now_us() + LOCK_US;
                }
                S->login_tries++;
                S->login_state = L_DELAY;
                S->login_until = timer_now_us() + FAIL_DELAY_US;
            }
        } else if ((unsigned char)c >= 0x20 && S->login_len + 1 < size) {
            buf[S->login_len++] = c;
            if (S->login_state == L_USER)
                send_now(&c, 1);
        }
    }
}

// シェルの受信バッファに入りきらない入力をためる。たまっている間は TCP を読まないので、送り手（大きな貼り付け）は待つ。
// 止めるキー（Ctrl-C・Ctrl-\\）がアプリに効いてカーネルが読まれていない入力を捨てたら、たまりも捨てる

static bool pend_flush_seen(void)
{
    unsigned f = monocs_console_input_flushes();
    if (f == S->pend_flushes)
        return false;
    S->pend_flushes = f;
    S->pend_len = 0;
    return true;
}

// ためた入力を、入るだけシェルに渡す。何か渡したら true
static bool pump_input(void)
{
    if (S->login_state != L_SHELL || S->pend_len == 0)
        return false;
    int k = monocs_console_input_some(S->pend, S->pend_len);
    if (pend_flush_seen() || k <= 0)
        return k > 0;
    memmove(S->pend, S->pend + k, (size_t)(S->pend_len - k));
    S->pend_len -= k;
    return true;
}

// 受け取った文字を、シェル（コンソール）かログインに渡す
static void deliver(const char *p, int n)
{
    if (S->login_state != L_SHELL) {
        login_input(p, n);
        return;
    }
    if (S->eat_enter_until) {
        int k = 0;
        if (timer_now_us() <= S->eat_enter_until)
            while (k < n && (p[k] == '\r' || p[k] == '\n' || p[k] == 0))
                k++;
        if (k > 0 || n > 0)
            S->eat_enter_until = 0;
        p += k;
        n -= k;
    }
    for (int i = 0; i < n; i++) {
        char c = p[i];
        if ((c == 0x03 || c == 0x1c) && S->pend_len > 0) {    // たまりより先に渡す（アプリを止められるように）
            int k = monocs_console_input_some(&c, 1);
            if (pend_flush_seen() || k == 1)
                continue;
        }
        if (S->pend_len < (int)sizeof S->pend)
            S->pend[S->pend_len++] = c;
    }
    pump_input();
}

static void receive(const unsigned char *p, int n)
{
    char in[512];
    int k = 0;
    for (int i = 0; i < n; i++) {
        unsigned char c = p[i];
        switch (S->rx_state) {
        case S_CR:  // CR の後の LF・NUL は捨てる（Enter は CR だけにする）
            S->rx_state = S_DATA;
            if (c == '\n' || c == 0)
                break;
            [[fallthrough]];
        case S_DATA:
            if (c == IAC) {
                S->rx_state = S_IAC;
            } else {
                in[k++] = (char)c;
                if (c == '\r')
                    S->rx_state = S_CR;
            }
            break;
        case S_IAC:
            S->rx_state = S_DATA;
            if (c == IAC)
                in[k++] = (char)IAC;
            else if (c == IP || c == BRK)
                in[k++] = 0x03;     // 割り込み（Ctrl-C と同じ）
            else if (c >= WILL && c <= DONT) {
                S->rx_cmd = c;
                S->rx_state = S_OPT;
            } else if (c == SB) {
                S->sb_len = 0;
                S->rx_state = S_SB;
            }
            break;
        case S_OPT:
            negotiate(S->rx_cmd, c);
            S->rx_state = S_DATA;
            break;
        case S_SB:
            if (c == IAC)
                S->rx_state = S_SB_IAC;
            else if (S->sb_len < (int)sizeof(S->sb_buf))
                S->sb_buf[S->sb_len++] = c;
            break;
        case S_SB_IAC:
            if (c == SE) {
                subnegotiation();
                S->rx_state = S_DATA;
            } else {
                if (S->sb_len < (int)sizeof(S->sb_buf))
                    S->sb_buf[S->sb_len++] = c;   // IAC IAC
                S->rx_state = S_SB;
            }
            break;
        }
        if (k == (int)sizeof(in)) {
            deliver(in, k);
            k = 0;
        }
    }
    if (k)
        deliver(in, k);
}

// ---- つなぐ・切る ----

static void end_session(void)
{
    if (S->login_state == L_SHELL)
        monocs_console_release(S->con_gen);
    S->pend_len = 0;
    monocs_tcp_close(S->h);
    S->h = -1;
    memset(S->login_pass, 0, sizeof S->login_pass);
}

// 写しにつないだ後（takeover: ほかの接続から引き継いだ）
static void attach_shell(bool takeover)
{
    S->con_gen = monocs_console_generation();
    S->login_state = L_SHELL;
    S->pend_len = 0;
    S->pend_flushes = monocs_console_input_flushes();
    S->closing = false;
    if (S->naws_rows > 0 && S->naws_cols > 0)
        monocs_console_set_size(S->naws_rows, S->naws_cols);
    if (!takeover)
        say("Monocs telnet\r\n");
    // アプリ（前の接続で動かした fd・mi など）が動いていれば何も入れない（入れると、そのアプリが Enter を受けた）
    if (!monocs_app_running())
        monocs_console_input(takeover ? "\x0c" : MONOCS_CONSOLE_REDRAW, 1);    // プロンプトと打ちかけの行を出させる（引き継いだら Ctrl-L で）
}

// コンソールにつなぐ（USB からはすぐ、Wi-Fi からはログインの後）。ほかの接続（切れずに残ったものも）が
// 使っていれば、引き継ぐかを聞く（答えは login_input）。false は接続を閉じた
static bool open_shell(void)
{
    if (monocs_console_open() != 0) {
        int idle = monocs_console_idle_ms();
        int sec = idle < 0 ? 0 : idle / 1000;
        char ago[48], msg[300];
        if (sec >= 3600)
            snprintf(ago, sizeof ago, "%dh %dm", sec / 3600, sec / 60 % 60);
        else if (sec >= 60)
            snprintf(ago, sizeof ago, "%dm %ds", sec / 60, sec % 60);
        else
            snprintf(ago, sizeof ago, "%ds", sec);
        snprintf(msg, sizeof msg,
                 "Monocs: the console is in use by another ssh or telnet session (no input for %s).\r\n"
                 "Take it over? The other session will be closed; running programs keep running. [y/N] ", ago);
        say(msg);
        S->login_state = L_ASK;    // コンソールは開いていない（end_session が閉じないように）
        S->login_until = timer_now_us() + LOGIN_IDLE_US;
        return true;
    }
    attach_shell(false);
    return true;
}

static void begin_session(int h)
{
    bool wifi = monocs_tcp_netif(h) != MONOCS_NETIF_USB;
    S->h = h;
    S->rx_state = S_DATA;
    S->out_len = S->out_pos = 0;
    S->naws_rows = S->naws_cols = 0;
    S->login_state = L_USER;
    S->login_len = S->login_tries = 0;
    if (wifi) {
        char user[64], ha1[33];
        const char *no = !monocs_auth_load(user, ha1) ? "Monocs: no password is set for access over Wi-Fi (run passwd on Monocs)\r\n"
                         : timer_now_us() < locked_until ? "Monocs: too many failures; try again later\r\n" : nullptr;
        if (no) {
            say(no);
            end_session();
            return;
        }
    }
    // 1 文字ずつ送る形にし、画面の大きさを知らせてもらう
    send_cmd(WILL, OPT_ECHO);
    send_cmd(WILL, OPT_SGA);
    send_cmd(DO, OPT_SGA);
    send_cmd(DO, OPT_NAWS);
    if (!wifi) {
        open_shell();
        return;
    }
    S->login_until = timer_now_us() + LOGIN_IDLE_US;
    say("Monocs login: ");
}

// ---- サービス ----

int service_start(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    for (S = sessions; S < sessions + SESSIONS; S++)
        S->h = -1;
    listener = monocs_tcp_listen(PORT);   // USB と Wi-Fi のどちらからも（Wi-Fi からのものはログインさせる）
    if (listener < 0) {
        printf("telnetd: cannot listen on port %d\n", PORT);
        return 1;
    }
    return 0;
}

void service_stop(void)
{
    for (S = sessions; S < sessions + SESSIONS; S++)
        if (S->h >= 0)
            end_session();
}

// 新しい接続に空いた場所を割り当てる
static void accept_session(int h)
{
    for (S = sessions; S < sessions + SESSIONS; S++)
        if (S->h < 0) {
            begin_session(h);
            return;
        }
    static const char busy[] = "Monocs: too many telnet sessions\r\n";
    monocs_tcp_send(h, busy, sizeof(busy) - 1, 1000);
    monocs_tcp_close(h);
}

// 1 つの接続（S）の仕事。何かしたら 1
static int poll_session(void)
{
    int work = 0;
    // ほかの接続に引き継がれた: 写しは閉じずに（もう新しい接続のもの）、この接続を閉じる。入力・大きさを渡す前に調べる
    if (S->login_state == L_SHELL && monocs_console_generation() != S->con_gen) {
        say("\r\nMonocs: another session took over the console\r\n");
        S->login_state = L_USER;
        end_session();
        return 1;
    }

    // 受信（ためた入力が多ければ、シェルが読むまで TCP を読まない）
    if (pump_input())
        work = 1;
    unsigned char in[1024];
    int n = S->pend_len > (int)sizeof S->pend - (int)sizeof in ? -1 : monocs_tcp_recv(S->h, in, sizeof(in), 0);
    if (n == 0 || n == -2) {    // 相手が閉じた
        end_session();
        return 1;
    }
    if (n > 0) {
        receive(in, n);
        work = 1;
        if (S->h < 0)
            return 1;
    }
    if (S->login_state != L_SHELL) {   // ログインの途中: コンソールにはまだつながっていない
        if (timer_now_us() >= S->login_until) {
            if (S->login_state != L_DELAY || S->login_tries >= LOGIN_TRIES || timer_now_us() < locked_until) {
                if (S->login_state == L_DELAY)
                    say("Login incorrect\r\n");
                end_session();      // 何も打たれない・まちがえすぎ
            } else {
                say("Login incorrect\r\n\r\nMonocs login: ");
                S->login_state = L_USER;
                S->login_len = 0;
                S->login_until = timer_now_us() + LOGIN_IDLE_US;
            }
            return 1;
        }
        return work;
    }

    // シェルで exit が打たれた: 残りの出力を送り切ってから閉じる
    if (monocs_console_hangup())
        S->closing = true;
    // 送信: コンソールの写しを読み、IAC を 2 重にして送る
    if (S->out_pos == S->out_len) {
        unsigned char raw[sizeof(S->out) / 2];
        int m = monocs_console_read(raw, sizeof(raw));
        if (m == 0 && S->closing) {
            end_session();
            return 1;
        }
        S->out_len = S->out_pos = 0;
        for (int i = 0; i < m; i++) {
            S->out[S->out_len++] = raw[i];
            if (raw[i] == IAC)
                S->out[S->out_len++] = IAC;
        }
    }
    if (S->out_pos < S->out_len) {
        int s = monocs_tcp_send(S->h, S->out + S->out_pos, S->out_len - S->out_pos, 0);
        if (s < 0) {
            end_session();
            return 1;
        }
        S->out_pos += s;
        work = 1;
    }
    return work;
}

int service_poll(void)
{
    int work = 0;
    int h = monocs_tcp_accept(listener, 0);
    if (h >= 0) {
        accept_session(h);
        work = 1;
    }
    for (S = sessions; S < sessions + SESSIONS; S++)
        if (S->h >= 0)
            work |= poll_session();
    return work;
}
