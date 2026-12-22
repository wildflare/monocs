.macro m a
add x0,x0,\a
.endm
m 1
m
.word undefined-1
 bogus
