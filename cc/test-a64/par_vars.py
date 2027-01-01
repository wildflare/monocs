#!/usr/bin/env python3
# 作る側（emit_text から届くすべての関数）が見るコアごとの変数のうち、ほかの側も使うものを、機械語から数え上げる。
# 手伝うコアへ写すもの（gen_jobs.c の GEN_SHARED）か、手伝うコアが自分で持つもの（下の OWN）のどちらにもなければ、写し忘れ。
#   python3 test-a64/par_vars.py      （cc/ で。run.sh の 19）
import collections, glob, os, re, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

# 手伝うコアが初めの状態から自分で使うもの: 作業場所・確保・結果をためる所・読む側の途中の状態（作る間は初めの値でよい）
OWN = set('''
pool_freelist ast_arena ast_arena_keep cc1_arena bitint_fn_map emitted in_emit_text codegen_fn current_file debug_file_id
debug_file_used debug_files eval_recover eval_strict ext_refs fnctx init names dt_nstructs dt_structs globals jump_ctx lvar_cnt
label_count error_jb in_compile small want_small job_grouped omp_outline output_file reg_analysis tmp_stack diag_fixit
diag_fixit_len diag_trailer cx_types vp active chunks last_hit total one_by_one batch batch_jb cur_unit gen_seq_cur
capfrag_keep frag_order_keep slot_memo cap_slot_memo capture_saved capture_buf shared_frags own_frags in_static_data
helper_state jobs njobs jobs_size
'''.split())
OWN_PREFIX = ('ir_',)       # 中間表現の状態（関数ごとに作り直す）

srcs = [f for f in sorted(glob.glob('*.c')) if not re.match(r'(ld.*|main.*|memlink.*)\.c$', f)]
calls, tls = collections.defaultdict(set), collections.defaultdict(set)
with tempfile.TemporaryDirectory() as tmp:
    def one(f):
        o = os.path.join(tmp, f[:-2] + '.o')
        subprocess.run(['gcc', '-std=gnu17', '-w', '-O0', '-fno-inline', '-ffunction-sections', '-fdata-sections',
                        '-DSLIMCC_LIBRARY', '-c', '-o', o, f], check=True)
        return f[:-2], subprocess.run(['nm', o], capture_output=True, text=True).stdout, \
            subprocess.run(['objdump', '-dr', '--no-show-raw-insn', o], capture_output=True, text=True).stdout
    with ThreadPoolExecutor(4) as ex:
        res = list(ex.map(one, srcs))
for mod, nm, dis in res:
    loc = {}                # static の名前は、ファイルごとに分ける
    for l in nm.splitlines():
        p = l.split()
        if p[-2] in 'tdb':
            loc[p[-1]] = mod + ':' + p[-1]
    cur = None
    for l in dis.splitlines():
        m = re.match(r'^[0-9a-f]+ <(.+)>:$', l)
        if m:
            cur = loc.get(m[1], m[1])
            continue
        m = re.search(r'R_AARCH64_(\w+)\s+(\S+)', l)
        if not m or not cur:
            continue
        s = re.sub(r'[+-]0x[0-9a-f]+$', '', m[2])
        sec = re.match(r'\.(?:text|tbss|tdata|data|bss|rodata)\.(?:rel\.ro\.)?(.+)', s)
        n = sec[1] if sec else s
        (tls if 'TLS' in m[1] else calls)[cur].add(loc.get(n, n))

def reach(roots, stop):
    seen, st = set(), list(roots)
    while st:
        f = st.pop()
        if f in seen or f in stop:
            continue
        seen.add(f)
        st += [g for g in calls.get(f, ()) if g in calls or g in tls]
    return {v: f for f in seen for v in tls.get(f, ())}

ERR = {'error', 'error_tok', 'error_ice', 'error_at'}       # 手分けの間は、ここに来たらやめる（gen_par_check）
gen = reach(['emit_text'], ERR)
rest = reach(['libslimcc:compile_body', 'slimcc_release', 'slimcc_set_foption'], {'emit_text'})
shared = set(re.findall(r'X\((\w+)\)', re.search(r'#define GEN_SHARED(.*?)\n\n', open('gen_jobs.c').read(), re.S)[1]))
if len(gen) < 100 or len(rest) < 100:
    sys.exit('par_vars: 呼び出しをたどれない（emit_text・compile_body の名前が変わった？）')
bad = []
for v in sorted(gen):
    n = re.sub(r'\.\d+$', '', v.split(':')[-1])
    if (v in rest or n.startswith('opt_')) and n not in shared and n not in OWN and not n.startswith(OWN_PREFIX):
        bad.append('%s（%s が見る）' % (v, gen[v]))
if bad:
    print('gen_jobs.c の GEN_SHARED にない: ' + ', '.join(bad))
    sys.exit(1)
print('%d 個（写す %d 個）' % (len(gen), len(shared)))
