// libpcap の、機種ごとの部分（Monocs。libpcap の pcap-null.c の代わりにつなぐ。作り方は tools/tcpdump/mktcpdump.sh）。
// パケットの写しはカーネルの monocs_capture_*（monocs_capture.h）から受け取り、絞り込みは libpcap の pcapint_filter で。
// 口は usb0・wlan0・lo と、全部をまとめた any（Linux の any と違い、イーサネットの形のまま出す）
#include <config.h>

#include <errno.h>
#include <monocs.h>
#include <stdlib.h>
#include <string.h>

#include "pcap-int.h"

struct pcap_monocs {
	uint64_t filtered;
	int opened, nonblock;
	pcap_direction_t dir;
};

static int
monocs_read(pcap_t *p, int max, pcap_handler callback, u_char *user)
{
	struct pcap_monocs *m = p->priv;
	int n = 0;

	// 1 つ届くまで（か、オプションの時間まで）待ち、たまっている分をまとめて渡す。Ctrl-C の関数（pcap_breakloop を
	// 呼ぶ）に気づくよう、0.1 秒ごとに見る
	int waited = 0, limit = p->opt.timeout > 0 ? p->opt.timeout : 0;
	while (PACKET_COUNT_IS_UNLIMITED(max) || n < max) {
		if (p->break_loop) {
			if (n)
				return n;
			p->break_loop = 0;
			return PCAP_ERROR_BREAK;
		}
		int step = n || m->nonblock ? 0 : 100;
		if (limit && step > limit - waited)
			step = limit - waited;
		monocs_capture_pkt k;
		int r = monocs_capture_read(&k, p->buffer, p->bufsize, step);
		if (r < 0) {
			pcapint_fmt_errmsg_for_errno(p->errbuf, PCAP_ERRBUF_SIZE, errno, "monocs_capture_read");
			return PCAP_ERROR;
		}
		if (r == 0) {
			waited += step;
			if (n || m->nonblock || (limit && waited >= limit))
				break;
			continue;
		}
		if ((m->dir == PCAP_D_IN && k.out) || (m->dir == PCAP_D_OUT && !k.out))
			continue;
		if (p->fcode.bf_insns && !pcapint_filter(p->fcode.bf_insns, p->fcode.bf_len, p->buffer, k.len, k.caplen)) {
			m->filtered++;
			continue;
		}
		struct pcap_pkthdr h = {
			.ts = {.tv_sec = k.time_us / 1000000, .tv_usec = k.time_us % 1000000},
			.caplen = k.caplen, .len = k.len,
		};
		callback(user, &h, p->buffer);
		n++;
	}
	return n;
}

static int
monocs_stats(pcap_t *p, struct pcap_stat *s)
{
	uint64_t pkts, drops;

	(void)p;
	monocs_capture_stats(&pkts, &drops);
	memset(s, 0, sizeof *s);
	s->ps_recv = (u_int)pkts;
	s->ps_drop = (u_int)drops;
	return 0;
}

static int
monocs_inject(pcap_t *p, const void *buf _U_, int size _U_)
{
	pcapint_strlcpy(p->errbuf, "sending packets is not supported on Monocs", PCAP_ERRBUF_SIZE);
	return PCAP_ERROR;
}

static int
monocs_setdirection(pcap_t *p, pcap_direction_t d)
{
	((struct pcap_monocs *)p->priv)->dir = d;
	return 0;
}

static int
monocs_getnonblock(pcap_t *p)
{
	return ((struct pcap_monocs *)p->priv)->nonblock;
}

static int
monocs_setnonblock(pcap_t *p, int on)
{
	((struct pcap_monocs *)p->priv)->nonblock = on;
	return 0;
}

static void
monocs_cleanup(pcap_t *p)
{
	struct pcap_monocs *m = p->priv;
	if (m->opened)
		monocs_capture_close();
	m->opened = 0;
	pcapint_cleanup_live_common(p);
}

// 口の番号（monocs_netif_list の並びで 1 から）。any は 0、なければ -1
static int
ifindex_of(const char *name)
{
	monocs_netif list[MONOCS_NETIF_MAX];
	int n = monocs_netif_list(list, MONOCS_NETIF_MAX);
	if (!strcmp(name, "any"))
		return 0;
	for (int i = 0; i < n; i++)
		if (!strcmp(list[i].name, name))
			return i + 1;
	return -1;
}

static int
monocs_activate(pcap_t *p)
{
	struct pcap_monocs *m = p->priv;
	int i = ifindex_of(p->opt.device);

	if (i < 0) {
		p->errbuf[0] = '\0';
		return PCAP_ERROR_NO_SUCH_DEVICE;
	}
	if (p->opt.rfmon)
		return PCAP_ERROR_RFMON_NOTSUP;
	if (p->snapshot <= 0 || p->snapshot > MAXIMUM_SNAPLEN)
		p->snapshot = MAXIMUM_SNAPLEN;
	p->bufsize = p->snapshot;
	p->buffer = malloc((size_t)p->bufsize);
	if (!p->buffer) {
		pcapint_fmt_errmsg_for_errno(p->errbuf, PCAP_ERRBUF_SIZE, errno, "malloc");
		return PCAP_ERROR;
	}
	if (monocs_capture_open(i, p->snapshot, p->opt.buffer_size) != 0) {
		int e = errno;
		if (e == EBUSY)
			pcapint_strlcpy(p->errbuf, "another program is already capturing", PCAP_ERRBUF_SIZE);
		else
			pcapint_fmt_errmsg_for_errno(p->errbuf, PCAP_ERRBUF_SIZE, e, "monocs_capture_open");
		monocs_cleanup(p);
		return PCAP_ERROR;
	}
	m->opened = 1;
	p->linktype = DLT_EN10MB;
	p->offset = 2;
	p->selectable_fd = -1;
	p->read_op = monocs_read;
	p->inject_op = monocs_inject;
	p->setfilter_op = pcapint_install_bpf_program;	// カーネルでは絞り込まない
	p->setdirection_op = monocs_setdirection;
	p->set_datalink_op = NULL;
	p->getnonblock_op = monocs_getnonblock;
	p->setnonblock_op = monocs_setnonblock;
	p->stats_op = monocs_stats;
	p->cleanup_op = monocs_cleanup;
	return 0;
}

pcap_t *
pcapint_create_interface(const char *device _U_, char *ebuf)
{
	pcap_t *p = PCAP_CREATE_COMMON(ebuf, struct pcap_monocs);
	if (p)
		p->activate_op = monocs_activate;
	return p;
}

static int
no_more_flags(const char *name _U_, bpf_u_int32 *flags _U_, char *ebuf _U_)
{
	return 0;	// 印は下で全部決めてから渡す
}

int
pcapint_platform_finddevs(pcap_if_list_t *devs, char *errbuf)
{
	monocs_netif list[MONOCS_NETIF_MAX];
	int n = monocs_netif_list(list, MONOCS_NETIF_MAX);

	for (int i = 0; i < n; i++) {
		bpf_u_int32 f = 0;
		if (list[i].kind == MONOCS_NETIF_LOOPBACK)
			f |= PCAP_IF_LOOPBACK | PCAP_IF_CONNECTION_STATUS_NOT_APPLICABLE;
		else
			f |= list[i].link ? PCAP_IF_CONNECTION_STATUS_CONNECTED : PCAP_IF_CONNECTION_STATUS_DISCONNECTED;
		if (list[i].kind == MONOCS_NETIF_WIFI)
			f |= PCAP_IF_WIRELESS;
		if (list[i].up)
			f |= PCAP_IF_UP;
		if (list[i].link)
			f |= PCAP_IF_RUNNING;
		if (!pcapint_find_or_add_dev(devs, list[i].name, f, no_more_flags, NULL, errbuf))
			return PCAP_ERROR;
	}
	if (n && !pcapint_find_or_add_dev(devs, "any", PCAP_IF_UP | PCAP_IF_RUNNING | PCAP_IF_CONNECTION_STATUS_NOT_APPLICABLE,
	    no_more_flags, "All interfaces", errbuf))
		return PCAP_ERROR;
	return 0;
}

const char *
pcap_lib_version(void)
{
	return PCAP_VERSION_STRING;
}
