; harness.com: SUPERTM.DRV's TURNSCALE (the VGA entry, unpacked: ST.BIN) called on a 320 x 200 buffer for each case
; of CASES.BIN (words: x, y, index, degrees, scale, flags), the shape table SHAPES.BIN; for each case the window
; WX0..WX0+WW-1, WY0..WY0+WH-1 of the buffer (cleared to 0 first) appended to OUT.BIN.
        org 100h
WX0     equ 96
WY0     equ 36
WW      equ 128
WH      equ 128

start:
        mov ah, 4Ah                 ; keep 64 KB
        mov bx, 1000h
        int 21h
        jc fail
        mov ah, 48h                 ; the driver
        mov bx, 800h
        int 21h
        jc fail
        mov [drvseg], ax
        mov ah, 48h                 ; the buffer
        mov bx, 1000h
        int 21h
        jc fail
        mov [bufseg], ax
        ; ST.BIN -> drvseg:0
        mov dx, fn_st
        mov ax, [drvseg]
        xor di, di
        mov cx, 8000h
        call load
        jc fail
        ; SHAPES.BIN -> ds:shapes
        mov dx, fn_shapes
        mov ax, ds
        mov di, shapes
        mov cx, 4000h
        call load
        jc fail
        ; CASES.BIN -> ds:cases
        mov dx, fn_cases
        mov ax, ds
        mov di, cases
        mov cx, 9000h
        call load
        jc fail
        mov [ncases], ax            ; bytes read
        ; the driver: not busy, its resolver ours
        mov es, [drvseg]
        mov word [es:0], 0
        mov word [es:0Ch], resolve
        mov [es:0Eh], cs
        mov ax, [es:2]              ; TURNSCALE's entry (slot 2)
        mov [entry], ax
        mov ax, [drvseg]
        mov [entry+2], ax
        ; the record and its rows
        mov ax, [bufseg]
        mov [rec], ax
        mov word [rec+2], rows
        mov word [rec+4], 0
        mov word [rec+6], 0
        mov word [rec+8], 319
        mov word [rec+10], 199
        xor ax, ax
        mov di, rows
        mov cx, 200
.r:     mov [di], ax
        add ax, 320
        add di, 2
        loop .r
        ; OUT.BIN
        mov ah, 3Ch
        xor cx, cx
        mov dx, fn_out
        int 21h
        jc fail
        mov [outh], ax
        mov si, cases
.case:  mov ax, si
        sub ax, cases
        cmp ax, [ncases]
        jae done
        push si
        ; clear the buffer
        mov es, [bufseg]
        xor di, di
        xor ax, ax
        mov cx, 32000
        rep stosw
        ; TURNSCALE(rec, x, y, shapes far, index, degrees, scale, flags)
        push word [si+10]
        push word [si+8]
        push word [si+6]
        push word [si+4]
        push ds
        push word shapes
        push word [si+2]
        push word [si]
        push word rec
        call far [entry]
        add sp, 18
        push cs
        pop ds
        push cs
        pop es
        ; the window out
        mov bx, [outh]
        mov dx, WY0 * 320 + WX0
        mov cx, WH
.w:     push cx
        push dx
        push ds
        mov ds, [cs:bufseg]
        mov cx, WW
        mov ah, 40h
        int 21h
        pop ds
        pop dx
        pop cx
        add dx, 320
        loop .w
        pop si
        add si, 12
        jmp .case
done:   mov ah, 3Eh
        mov bx, [outh]
        int 21h
        mov ax, 4C00h
        int 21h
fail:   mov dx, msg_fail
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

; load: file name ds:dx into ax:di, at most cx bytes; ax = bytes read, CF on error
load:   push ax
        push cx
        mov ax, 3D00h
        int 21h
        pop cx
        pop es
        jc .e
        mov bx, ax
        push ds
        push es
        pop ds
        mov dx, di
        mov ah, 3Fh
        int 21h
        pop ds
        jc .e
        push ax
        mov ah, 3Eh
        int 21h
        pop ax
        clc
.e:     ret

; the driver's shape resolver: the far pointer as it is (dx:ax)
resolve:
        push bp
        mov bp, sp
        mov ax, [bp+6]
        mov dx, [bp+8]
        pop bp
        retf

fn_st     db 'ST.BIN', 0
fn_shapes db 'SHAPES.BIN', 0
fn_cases  db 'CASES.BIN', 0
fn_out    db 'OUT.BIN', 0
msg_fail  db 'harness failed', 13, 10, '$'
drvseg  dw 0
bufseg  dw 0
outh    dw 0
ncases  dw 0
entry   dd 0
rec     times 16 db 0
rows    times 200 dw 0
shapes  times 4000h db 0
cases:
