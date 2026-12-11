// slimcc の出すコードの速さを測るベンチマーク: switch で回る小さなインタープリタ（間接分岐。置き場所で大きく揺れる）（tools/slimcc/appbench.sh）
#include <stdio.h>
enum{PUSH,ADD,SUB,JNZ,DUP,SWAP,POP,HALT,LT,JMP,LOAD,STORE};
int main(void){
 // sum loop: acc=0; i=N; while(i){acc+=i; i--;}
 int code[]={PUSH,0,STORE,0, PUSH,30000000,STORE,1, LOAD,1,JNZ,14,JMP,30, LOAD,0,LOAD,1,ADD,STORE,0, LOAD,1,PUSH,1,SUB,STORE,1, JMP,8, HALT};
 long st[64];int sp=0,pc=0;long vars[4]={0};
 for(;;){switch(code[pc++]){case PUSH:st[sp++]=code[pc++];break;case ADD:sp--;st[sp-1]+=st[sp];break;case SUB:sp--;st[sp-1]-=st[sp];break;
 case JNZ:{int t=code[pc++];if(st[--sp])pc=t;}break;case DUP:st[sp]=st[sp-1];sp++;break;case SWAP:{long t=st[sp-1];st[sp-1]=st[sp-2];st[sp-2]=t;}break;
 case POP:sp--;break;case LT:sp--;st[sp-1]=st[sp-1]<st[sp];break;case JMP:pc=code[pc];break;case LOAD:st[sp++]=vars[code[pc++]];break;
 case STORE:vars[code[pc++]]=st[--sp];break;case HALT:printf("%ld\n",vars[0]);return 0;}}}
