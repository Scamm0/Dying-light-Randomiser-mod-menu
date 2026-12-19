; 0.24.3 research (dialogue_live.cpp): pass-through stubs for the engine's sound functions imported by gamedll.
; Each stub saves every argument register (rcx, rdx, r8, r9 and xmm0-xmm3, which these functions use for their float
; arguments), calls SoundInspect(index, arg2, arg3) to look at the sound name, restores them all and jumps to the
; game's own function, so the call itself goes through exactly as the game made it (stack arguments untouched).

EXTERN SoundInspect:PROC
EXTERN g_swOrig:QWORD
EXTERN DlgSoundName:PROC
EXTERN g_dlgOrig:QWORD
EXTERN SzCreateObj:PROC
EXTERN g_szBox:QWORD

.code

SOUNDSTUB MACRO idx
SoundStub&idx& PROC
    sub     rsp, 88h                    ; 8 (return address) + 88h = 90h: rsp is 16-byte aligned for the call
    mov     [rsp+20h], rcx
    mov     [rsp+28h], rdx
    mov     [rsp+30h], r8
    mov     [rsp+38h], r9
    movdqu  xmmword ptr [rsp+40h], xmm0
    movdqu  xmmword ptr [rsp+50h], xmm1
    movdqu  xmmword ptr [rsp+60h], xmm2
    movdqu  xmmword ptr [rsp+70h], xmm3
    mov     ecx, idx
    mov     rdx, [rsp+28h]
    mov     r8, [rsp+30h]
    call    SoundInspect
    mov     rcx, [rsp+20h]
    mov     rdx, [rsp+28h]
    mov     r8, [rsp+30h]
    mov     r9, [rsp+38h]
    movdqu  xmm0, xmmword ptr [rsp+40h]
    movdqu  xmm1, xmmword ptr [rsp+50h]
    movdqu  xmm2, xmmword ptr [rsp+60h]
    movdqu  xmm3, xmmword ptr [rsp+70h]
    add     rsp, 88h
    lea     rax, g_swOrig
    jmp     qword ptr [rax + idx*8]
SoundStub&idx& ENDP
ENDM

SOUNDSTUB 0
SOUNDSTUB 1
SOUNDSTUB 2
SOUNDSTUB 3
SOUNDSTUB 4
SOUNDSTUB 5
SOUNDSTUB 6
SOUNDSTUB 7
SOUNDSTUB 8
SOUNDSTUB 9

; 0.24.4: the engine sound manager's "create sound" (vtable slot 0x200, name as a char* in r8). DlgSoundName(name)
; returns a replacement name or null; every other argument register goes through untouched.
DlgSoundStub PROC
    sub     rsp, 88h
    mov     [rsp+20h], rcx
    mov     [rsp+28h], rdx
    mov     [rsp+30h], r8
    mov     [rsp+38h], r9
    movdqu  xmmword ptr [rsp+40h], xmm0
    movdqu  xmmword ptr [rsp+50h], xmm1
    movdqu  xmmword ptr [rsp+60h], xmm2
    movdqu  xmmword ptr [rsp+70h], xmm3
    mov     rcx, r8
    call    DlgSoundName
    test    rax, rax
    jz      keep
    mov     [rsp+30h], rax
keep:
    mov     rcx, [rsp+20h]
    mov     rdx, [rsp+28h]
    mov     r8, [rsp+30h]
    mov     r9, [rsp+38h]
    movdqu  xmm0, xmmword ptr [rsp+40h]
    movdqu  xmm1, xmmword ptr [rsp+50h]
    movdqu  xmm2, xmmword ptr [rsp+60h]
    movdqu  xmm3, xmmword ptr [rsp+70h]
    add     rsp, 88h
    jmp     qword ptr [g_dlgOrig]
DlgSoundStub ENDP

; 0.25.2: random safe zone zombies. CreateObject from AIDeadBodySpawnBoxAuto's spawn function: keep rsi (the spawner)
; for SzCreateObj, which has the same arguments as CreateObject.
SzCreateObjStub PROC
    mov qword ptr [g_szBox], rsi
    jmp SzCreateObj
SzCreateObjStub ENDP

END