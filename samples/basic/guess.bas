10 REM 数当て。基本: INPUT・IF・乱数
20 RANDOMIZE
30 A=INT(RND(1)*100)+1:N=0
40 PRINT "1 から 100 までの数を当ててください"
50 INPUT "いくつ";X:N=N+1
60 IF X<A THEN PRINT "もっと大きい":GOTO 50
70 IF X>A THEN PRINT "もっと小さい":GOTO 50
80 PRINT "当たり！";N;"回で当たりました"
90 INPUT "もう一度 (y/n)";Y$
100 IF Y$="y" OR Y$="Y" THEN 30
