# GCC の .o を、.inst の並びの C の __asm__ にする（関数の中の分岐は番地の差のままなので、関数ごとに丸ごと写せる）
import subprocess,re,sys
o,out=sys.argv[1:]
d=subprocess.run(['objdump','-dr','-j','.text',o],capture_output=True,text=True).stdout
if 'R_AARCH64' in d: sys.exit('再配置がある:\n'+'\n'.join(l for l in d.split('\n') if 'R_AARCH64' in l))
f=open(out,'w'); f.write('__asm__(".text\\n.balign 16\\n"\n')
for l in d.split('\n'):
    m=re.match(r'[0-9a-f]+ <(\w+)>:',l)
    if m: f.write('".balign 16\\n.globl %s\\n.type %s, %%function\\n%s:\\n"\n'%((m[1],)*3)); continue
    m=re.match(r'\s+[0-9a-f]+:\s+([0-9a-f]{8})\s',l)
    if m: f.write('".inst 0x%s\\n"\n'%m[1])
f.write(');\n')
