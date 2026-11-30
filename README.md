# System_software
2026-2 시스템소프트웨어 구현과제입니다.


중간 과제의 경우 SIC/XE를 VMware 상의 Linux OS에서 C 코드를 통해 SIC/XE 어셈블러를 구현하고, 어셈블리 명령어를 Object Code로 전환하는 프로세스를 구현했습니다.
교수님께서 올려주신 스켈레톤 코드에서 구현이 필요한 부분을 완성했고, PC-relative 방식이 불가하면 Base-relative로, 그것도 불가하면 Format 4로 진행하도록 구현했으며, 추가적으로 H/T/M/E record 출력을 추가 구현했습니다.

다음은 출력 예시입니다.
```
=== SYMTAB (7) ===
FIRST      1000
CLOOP      1003
ENDFIL     1018
RETADR     101B
LENGTH     101E
ZERO       1021
BUFFER     1024

===============================================================
Line | Label     | Opcode | Operand        | LOC  | ObjectCode
---------------------------------------------------------------
   1 | COPY      | START  | 1000           | 1000 |           
   2 | FIRST     | STL    | RETADR         | 1000 | 172018    
   3 | CLOOP     | +JSUB  | RDREC          | 1003 | 4B100000  
   4 |           | LDA    | LENGTH         | 1007 | 032014    
   5 |           | COMP   | ZERO           | 100A | 2B2014    
   6 |           | JEQ    | ENDFIL         | 100D | 332008    
   7 |           | BASE   | LENGTH         | 1010 |           
   8 |           | +LDA   | LENGTH         | 1010 | 0310101E  
   9 |           | +STA   | BUFFER,X       | 1014 | 0F901024  
   10 | ENDFIL    | RSUB   |                | 1018 | 4F0000    
   11 | RETADR    | RESW   | 1              | 101B |           
   12 | LENGTH    | RESW   | 1              | 101E |           
   13 | ZERO      | WORD   | 0              | 1021 | 000000    
   14 | BUFFER    | RESB   | 4096           | 1024 |           
   15 |           | END    | FIRST          | 2024 |           
===============================================================

=== OBJECT PROGRAM ===
H^COPY  ^001000^001024
T^001000^1B^1720184B1000000320142B20143320080310101E0F9010244F0000
T^001021^03^000000
M^001004^05^+RDREC
E^001000
```

