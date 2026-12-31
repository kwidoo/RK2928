 .arm
 cpsid if, #0x13
 mov r0,#0
 ldr r1,=2928
 ldr r2,=0x60000800
 ldr ip,=0x60408000
 bx ip
 .ltorg
