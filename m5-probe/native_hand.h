/* Step 4: hand-written native bodies for hot guest functions (fast mode).
   tools/native_banks.py --hand FILE puts M5H_<entry>() right after the
   function's entry label; verify mode never does. Each body:
   - works on the generated function's register and flag locals (R_n,
     F_N/F_Z/F_C/F_V) and leaves them, the stack words and memory exactly
     as the ARM code would on return (registers it clobbers included);
   - charges the same cycles to _lc as the generated code: 1 per ARM
     instruction, executed or skipped, plus 1 per memory access performed
     (a taken branch is 1 in all);
   - returns as the generated "bx lr" does (M5H_BX_LR).
   It does not poll for a yield inside its loop: one call is short. */
#ifndef M5_NATIVE_HAND_H
#define M5_NATIVE_HAND_H

extern uint32_t m5h_calls;   /* main.c: reported as hand_calls= */
#define M5H_BX_LR() do { ++m5h_calls; uint32_t _hbx = R_14; \
    R_15 = _hbx & ((_hbx & 1u) ? ~1u : ~3u); \
    if (_hbx & 1u) R_CPSR |= CPSR_T_BIT; else R_CPSR &= ~CPSR_T_BIT; \
    if (runtime_call_should_return(R_15)) { M5N_SP(); return; } \
    M5N_SP(); runtime_dispatch_with_exchange(_hbx); return; } while (0)

/* 020AB808: case-insensitive string compare (ARM).
     push {lr}; sub sp,#4; r3 = [pc+0x74] (128-byte fold table)
     loop: r2 = *r0++ (< 0x80: r3[r2]); r14 = *r1++ (< 0x80: r3[r14])
           r12 = r2; r2 = r14
           r12 < r2: return -1;  r12 > r2: return 1;  r12 == 0: return 0 */
#define M5H_020AB808() do { \
    uint32_t _sp = R_13, _tab, _x, _y, _a = R_0, _b = R_1; \
    bus_write_u32((_sp - 4u) & ~3u, R_14); \
    _tab = bus_read_u32(0x020AB88Cu); \
    _lc += 5u; \
    for (;;) { \
        _x = bus_read_u8(_a); _a += 1u; \
        if (_x < 0x80u) { _x = bus_read_u8(_tab + _x); _lc += 8u; } else _lc += 6u; \
        _y = bus_read_u8(_b); _b += 1u; \
        if (_y < 0x80u) { _y = bus_read_u8(_tab + _y); _lc += 9u; } else _lc += 7u; \
        _lc += 2u; \
        if (_x < _y) { R_0 = 0xFFFFFFFFu; F_N = 1u; F_Z = 0u; F_C = 0u; F_V = 0u; _lc += 5u; break; } \
        _lc += 5u; \
        if (_x > _y) { R_0 = 1u; F_N = 0u; F_Z = 0u; F_C = 1u; F_V = 0u; _lc += 5u; break; } \
        _lc += 5u; \
        if (_x) { _lc += 1u; continue; } \
        R_0 = 0u; F_N = 0u; F_Z = 1u; F_C = 1u; F_V = 0u; _lc += 6u; break; \
    } \
    R_1 = _b; R_2 = _y; R_3 = _tab; R_12 = _x; \
    R_14 = bus_read_u32((_sp - 4u) & ~3u); R_13 = _sp; \
    M5H_BX_LR(); } while (0)

/* Flags of "cmp a,b" (ARM SUB). */
#define M5H_CMP(a, b) do { uint32_t _ca = (a), _cb = (b), _cr = _ca - _cb; \
    F_N = _cr >> 31; F_Z = _cr == 0u; F_C = _ca >= _cb; F_V = ((_ca ^ _cb) & (_ca ^ _cr)) >> 31; } while (0)
#define M5H_LT(a, b) ((int32_t)(a) < (int32_t)(b))   /* N != V of a - b */

/* NitroSDK MI_ fill/copy family (02088C44..02088D24). r0/r1/r2 as the SDK:
   fill: r0 = value, r1 = dst, r2 = bytes; copy: r0 = src, r1 = dst, r2 = bytes. */

/* 02088C44 Fill16: mov r3,#0; L: cmp r3,r2; strhlt r0,[r1,r3]; addlt r3,#2; blt L; bx lr */
#define M5H_02088C44() do { \
    uint32_t _i = 0u; _lc += 1u; \
    while (M5H_LT(_i, R_2)) { bus_write_u16((R_1 + _i) & ~1u, (uint16_t)(R_0 & 0xFFFFu)); _i += 2u; _lc += 5u; } \
    M5H_CMP(_i, R_2); R_3 = _i; _lc += 5u; \
    M5H_BX_LR(); } while (0)

/* 02088C5C Copy16: mov r12,#0; L: cmp r12,r2; ldrhlt r3,[r0,r12]; strhlt r3,[r1,r12]; addlt r12,#2; blt L; bx lr */
#define M5H_02088C5C() do { \
    uint32_t _i = 0u; _lc += 1u; \
    while (M5H_LT(_i, R_2)) { { uint32_t _e = R_0 + _i, _h = bus_read_u16(_e & ~1u); R_3 = (_e & 1u) ? ((_h >> 8) | (_h << 24)) : _h; } bus_write_u16((R_1 + _i) & ~1u, (uint16_t)(R_3 & 0xFFFFu)); _i += 2u; _lc += 7u; } \
    M5H_CMP(_i, R_2); R_12 = _i; _lc += 6u; \
    M5H_BX_LR(); } while (0)

/* 02088C78 Fill32: add r12,r1,r2; L: cmp r1,r12; stmlt r1!,{r0}; blt L; bx lr */
#define M5H_02088C78() do { \
    R_12 = R_1 + R_2; _lc += 1u; \
    while (M5H_LT(R_1, R_12)) { bus_write_u32(R_1 & ~3u, R_0); R_1 += 4u; _lc += 4u; } \
    M5H_CMP(R_1, R_12); _lc += 4u; \
    M5H_BX_LR(); } while (0)

/* 02088C8C Copy32: add r12,r1,r2; L: cmp r1,r12; ldmlt r0!,{r2}; stmlt r1!,{r2}; blt L; bx lr */
#define M5H_02088C8C() do { \
    R_12 = R_1 + R_2; _lc += 1u; \
    while (M5H_LT(R_1, R_12)) { R_2 = bus_read_u32(R_0 & ~3u); R_0 += 4u; bus_write_u32(R_1 & ~3u, R_2); R_1 += 4u; _lc += 6u; } \
    M5H_CMP(R_1, R_12); _lc += 5u; \
    M5H_BX_LR(); } while (0)

/* 02088CA4 FillFast: push {r4-r9}; r9 = r1+r2; r12 = r1+(r2>>5<<5); r2..r8 = r0;
   L1: cmp r1,r12; stmlt r1!,{r0,r2-r8}; blt L1;  L2: cmp r1,r9; stmlt r1!,{r0}; blt L2;
   pop {r4-r9}; bx lr. r4-r9 come back from the stack. */
#define M5H_02088CA4() do { \
    uint32_t _sp = R_13 - 24u, _end = R_1 + R_2, _k; \
    bus_write_u32(_sp & ~3u, R_4); bus_write_u32((_sp + 4u) & ~3u, R_5); bus_write_u32((_sp + 8u) & ~3u, R_6); \
    bus_write_u32((_sp + 12u) & ~3u, R_7); bus_write_u32((_sp + 16u) & ~3u, R_8); bus_write_u32((_sp + 20u) & ~3u, R_9); \
    R_12 = R_1 + ((R_2 >> 5) << 5); R_2 = R_3 = R_0; _lc += 7u + 3u + 7u; \
    while (M5H_LT(R_1, R_12)) { for (_k = 0; _k < 8u; _k++) bus_write_u32((R_1 + 4u * _k) & ~3u, R_0); R_1 += 32u; _lc += 11u; } \
    _lc += 3u; \
    while (M5H_LT(R_1, _end)) { bus_write_u32(R_1 & ~3u, R_0); R_1 += 4u; _lc += 4u; } \
    M5H_CMP(R_1, _end); _lc += 3u; \
    R_4 = bus_read_u32(_sp & ~3u); R_5 = bus_read_u32((_sp + 4u) & ~3u); R_6 = bus_read_u32((_sp + 8u) & ~3u); \
    R_7 = bus_read_u32((_sp + 12u) & ~3u); R_8 = bus_read_u32((_sp + 16u) & ~3u); R_9 = bus_read_u32((_sp + 20u) & ~3u); \
    _lc += 7u + 1u; \
    M5H_BX_LR(); } while (0)

/* 02088CF0 CopyFast: push {r4-r10}; r10 = r1+r2; r12 = r1+(r2>>5<<5);
   L1: cmp r1,r12; ldmlt r0!,{r2-r9}; stmlt r1!,{r2-r9}; blt L1;
   L2: cmp r1,r10; ldmlt r0!,{r2}; stmlt r1!,{r2}; blt L2; pop {r4-r10}; bx lr.
   r2 and r3 keep the last words loaded (r3 is not saved). */
#define M5H_02088CF0() do { \
    uint32_t _sp = R_13 - 28u, _end = R_1 + R_2, _k, _w[8]; \
    bus_write_u32(_sp & ~3u, R_4); bus_write_u32((_sp + 4u) & ~3u, R_5); bus_write_u32((_sp + 8u) & ~3u, R_6); \
    bus_write_u32((_sp + 12u) & ~3u, R_7); bus_write_u32((_sp + 16u) & ~3u, R_8); bus_write_u32((_sp + 20u) & ~3u, R_9); \
    bus_write_u32((_sp + 24u) & ~3u, R_10); \
    R_12 = R_1 + ((R_2 >> 5) << 5); _lc += 8u + 3u; \
    while (M5H_LT(R_1, R_12)) { \
        for (_k = 0; _k < 8u; _k++) _w[_k] = bus_read_u32((R_0 + 4u * _k) & ~3u); R_0 += 32u; \
        for (_k = 0; _k < 8u; _k++) bus_write_u32((R_1 + 4u * _k) & ~3u, _w[_k]); R_1 += 32u; \
        R_2 = _w[0]; R_3 = _w[1]; _lc += 20u; } \
    _lc += 4u; \
    while (M5H_LT(R_1, _end)) { R_2 = bus_read_u32(R_0 & ~3u); R_0 += 4u; bus_write_u32(R_1 & ~3u, R_2); R_1 += 4u; _lc += 6u; } \
    M5H_CMP(R_1, _end); _lc += 4u; \
    R_4 = bus_read_u32(_sp & ~3u); R_5 = bus_read_u32((_sp + 4u) & ~3u); R_6 = bus_read_u32((_sp + 8u) & ~3u); \
    R_7 = bus_read_u32((_sp + 12u) & ~3u); R_8 = bus_read_u32((_sp + 16u) & ~3u); R_9 = bus_read_u32((_sp + 20u) & ~3u); \
    R_10 = bus_read_u32((_sp + 24u) & ~3u); _lc += 8u + 1u; \
    M5H_BX_LR(); } while (0)

/* ---- V58 hand bodies with folded calls (NitroSDK OS mutex family) ----
   A hand body may run a callee's body inline. M5H_ENTER does what the
   generated "bl" + runtime_link_call + the callee's entry poll do (return
   hint, _lc flush, yield check); on a yield it returns exactly as the
   generated caller would, and the scheduler resumes at the callee's entry
   PC (a resume label of its generated function). M5H_LEAVE is the callee's
   "bx lr" back to ret. Uncommon cases jump into the enclosing generated
   function at one of its kept labels, with every local consistent. */
#define M5H_ENTER(target, ret) do { R_14 = (ret); m5n_push_return(R_CPSR, (ret)); _lc += 1u; R_15 = (target); \
    M5N_SP(); if (runtime_should_yield()) { M5N_RLC(); if (runtime_unwinding()) return; \
    if (R_15 != (ret)) { runtime_call_cancel_return(ret); return; } } } while (0)
#define M5H_LEAVE(ret) do { _lc += 1u; R_15 = (ret); if (!runtime_call_should_return(ret)) { \
    M5N_SP(); runtime_dispatch_with_exchange(ret); M5N_RLC(); if (runtime_unwinding()) return; \
    if (R_15 != (ret)) { runtime_call_cancel_return(ret); return; } } } while (0)
/* bl OS_DisableIrq / OS_RestoreIrq (020882E0 / 020882F4) as the generated
   code's admitted inline leaf: same registers, CPSR, fast-limit reset and
   cycles (bl 1 + 4 or 5 + bx 1). The caller checked M5H_IRQ_LEAF_OK and a
   privileged mode (the MSR then stays inline). */
void mph_arm9_coverage_020882cc(void);
#define M5H_IRQ_LEAF_OK() ({ static NdsLinkSlot _hls = {0, 0u, 0x020882E0u, 0}; \
    (M5N_CPSR_VAL & 0x1Fu) != 0x10u && runtime_inline_leaf_admit(&_hls, mph_arm9_coverage_020882cc); })
#define M5H_DISABLE_IRQ(ret) do { R_14 = (ret); R_0 = M5N_CPSR_VAL; R_1 = R_0 | 0x80u; \
    M5N_SET_CPSR((M5N_CPSR_VAL & ~0xFFu) | (R_1 & 0xFFu)); M5N_MSR_LIMIT(); R_0 &= 0x80u; R_15 = (ret); _lc += 6u; } while (0)
#define M5H_RESTORE_IRQ(ret) do { R_14 = (ret); R_1 = M5N_CPSR_VAL; R_2 = (R_1 & ~0x80u) | R_0; \
    M5N_SET_CPSR((M5N_CPSR_VAL & ~0xFFu) | (R_2 & 0xFFu)); M5N_MSR_LIMIT(); R_0 = R_1 & 0x80u; R_15 = (ret); _lc += 7u; } while (0)
/* V64: the same three leaves (and OS_EnableIrq 020882CC) at an ordinary
   fused BL site (native_banks.py): the bl's own cycle is already in _lc,
   so these charge the leaf's 4 or 5 instructions + its bx. The site checks
   M5N_LEAF_ADMIT, ARM state, a privileged mode and the yield check first. */
#define M5H_SITE_DISABLE_IRQ(ret) do { _lc -= 1u; M5H_DISABLE_IRQ(ret); } while (0)
#define M5H_SITE_RESTORE_IRQ(ret) do { _lc -= 1u; M5H_RESTORE_IRQ(ret); } while (0)
#define M5H_SITE_ENABLE_IRQ(ret) do { R_14 = (ret); R_0 = M5N_CPSR_VAL; R_1 = R_0 & ~0x80u; \
    M5N_SET_CPSR((M5N_CPSR_VAL & ~0xFFu) | (R_1 & 0xFFu)); M5N_MSR_LIMIT(); R_0 &= 0x80u; R_15 = (ret); _lc += 5u; } while (0)
/* ...and only when the callee's entry poll would not yield (the cycles the
   call would have flushed are below the fast limit): the same transfer as
   the call, minus the return hint pushed and popped again. */
#define M5H_SITE_OK() (!(R_CPSR & CPSR_T_BIT) && (M5N_CPSR_VAL & 0x1Fu) != 0x10u && g_runtime_cycles + _lc < g_nds_fast_limit)
#define M5H_RD(a) bus_read_u32((a) & ~3u)
#define M5H_WR(a, v) bus_write_u32((a) & ~3u, (v))
/* 02087048 OSi_EnqueueTail(thread r0, mutex r1): ldr r2,[r0,#0x8c]; cmp r2,#0;
   streq r1,[r0,#0x88]; strne r1,[r2,#0x10]; str r2,[r1,#0x14]; mov r2,#0;
   str r2,[r1,#0x10]; str r1,[r0,#0x8c] (bx lr: M5H_LEAVE) */
#define M5H_ENQ_BODY() do { R_2 = M5H_RD(R_0 + 0x8Cu); M5H_CMP(R_2, 0u); \
    if (R_2 == 0u) M5H_WR(R_0 + 0x88u, R_1); else M5H_WR(R_2 + 0x10u, R_1); \
    M5H_WR(R_1 + 0x14u, R_2); R_2 = 0u; M5H_WR(R_1 + 0x10u, 0u); M5H_WR(R_0 + 0x8Cu, R_1); _lc += 13u; } while (0)
/* 02087024 OSi_DequeueItem(thread r0, mutex r1): r2 = next, r1 = prev;
   next ? next->prev = prev : thread->tail = prev; prev ? prev->next = next : thread->head = next */
#define M5H_DEQ_BODY() do { R_2 = M5H_RD(R_1 + 0x10u); R_1 = M5H_RD(R_1 + 0x14u); M5H_CMP(R_2, 0u); \
    if (R_2 == 0u) M5H_WR(R_0 + 0x8Cu, R_1); else M5H_WR(R_2 + 0x14u, R_1); M5H_CMP(R_1, 0u); \
    if (R_1 == 0u) M5H_WR(R_0 + 0x88u, R_2); else M5H_WR(R_1 + 0x10u, R_2); _lc += 12u; } while (0)

/* 02087198 OS_LockMutex(mutex r0). Free or own mutex: by hand (the free
   case folds the OSi_EnqueueTail call); held by another thread: the
   generated code (it sleeps the thread). The pre-check only reads RAM. */
#define M5H_02087198() do { \
    uint32_t _sp = R_13, _m = R_0, _cur, _own; \
    if (!M5H_IRQ_LEAF_OK() || !M5N_IN_RAM(_m) || (_m & 3u)) break; \
    _cur = M5H_RD(M5H_RD(0x02087220u) + 4u); _own = M5H_RD(_m + 8u); \
    if (_own != 0u && _own != _cur) break; \
    M5H_WR(_sp - 20u, R_4); M5H_WR(_sp - 16u, R_5); M5H_WR(_sp - 12u, R_6); M5H_WR(_sp - 8u, R_7); M5H_WR(_sp - 4u, R_14); \
    R_13 = _sp - 24u; R_5 = _m; _lc += 6u + 1u + 1u; \
    M5H_DISABLE_IRQ(0x020871A8u); \
    R_1 = M5H_RD(0x02087220u); R_4 = R_0; R_7 = M5H_RD(R_1 + 4u); R_6 = 0u; _lc += 2u + 1u + 2u + 1u; \
    R_0 = M5H_RD(R_5 + 8u); M5H_CMP(R_0, 0u); _lc += 2u + 1u + 1u; \
    if (R_0 == 0u) { \
        M5H_WR(R_5 + 8u, R_7); R_1 = M5H_RD(R_5 + 12u); R_0 = R_7; R_2 = R_1 + 1u; R_1 = R_5; M5H_WR(R_5 + 12u, R_2); \
        _lc += 2u + 2u + 1u + 1u + 1u + 2u; \
        M5H_ENTER(0x02087048u, 0x020871E0u); M5H_ENQ_BODY(); M5H_LEAVE(0x020871E0u); \
        _lc += 1u; /* b 0x0208720C */ \
    } else if (R_0 == R_7) { \
        M5H_CMP(R_0, R_7); R_0 = M5H_RD(R_5 + 12u) + 1u; M5H_WR(R_5 + 12u, R_0); _lc += 1u + 2u + 1u + 2u + 1u; \
    } else { R_15 = 0x020871E4u; goto L_020871E4; } /* bne taken: its cycle is counted above */ \
    R_0 = R_4; _lc += 1u; \
    M5H_RESTORE_IRQ(0x02087214u); \
    R_13 += 4u; R_4 = M5H_RD(R_13); R_5 = M5H_RD(R_13 + 4u); R_6 = M5H_RD(R_13 + 8u); R_7 = M5H_RD(R_13 + 12u); \
    R_14 = M5H_RD(R_13 + 16u); R_13 += 20u; _lc += 1u + 6u + 1u; \
    M5H_BX_LR(); } while (0)

/* 0208706C OS_TryLockMutex(mutex r0): returns 1 if now owned, else 0. */
#define M5H_0208706C() do { \
    uint32_t _sp = R_13; \
    if (!M5H_IRQ_LEAF_OK()) break; \
    M5H_WR(_sp - 16u, R_4); M5H_WR(_sp - 12u, R_5); M5H_WR(_sp - 8u, R_6); M5H_WR(_sp - 4u, R_14); R_13 = _sp - 16u; \
    R_5 = R_0; _lc += 5u + 1u; \
    M5H_DISABLE_IRQ(0x02087078u); \
    R_2 = M5H_RD(R_5 + 8u); R_1 = M5H_RD(0x020870DCu); R_4 = R_0; M5H_CMP(R_2, 0u); R_0 = M5H_RD(R_1 + 4u); \
    _lc += 2u + 2u + 1u + 1u + 2u + 1u; \
    if (R_2 == 0u) { \
        M5H_WR(R_5 + 8u, R_0); R_2 = M5H_RD(R_5 + 12u); R_1 = R_5; R_2 += 1u; M5H_WR(R_5 + 12u, R_2); \
        _lc += 2u + 2u + 1u + 1u + 2u; \
        M5H_ENTER(0x02087048u, 0x020870A8u); M5H_ENQ_BODY(); M5H_LEAVE(0x020870A8u); \
        R_6 = 1u; _lc += 1u + 1u; \
    } else { \
        M5H_CMP(R_2, R_0); \
        if (R_2 == R_0) { R_0 = M5H_RD(R_5 + 12u); R_6 = 1u; R_0 += 1u; M5H_WR(R_5 + 12u, R_0); _lc += 1u + 2u + 1u + 1u + 2u + 1u; } \
        else { R_6 = 0u; _lc += 1u + 1u + 1u + 1u + 1u + 1u; } \
    } \
    R_0 = R_4; _lc += 1u; \
    M5H_RESTORE_IRQ(0x020870D0u); \
    R_0 = R_6; R_4 = M5H_RD(R_13); R_5 = M5H_RD(R_13 + 4u); R_6 = M5H_RD(R_13 + 8u); R_14 = M5H_RD(R_13 + 12u); R_13 += 16u; \
    _lc += 1u + 5u + 1u; \
    M5H_BX_LR(); } while (0)

/* 02087128 OS_UnlockMutex(mutex r0). Owner: count - 1; at 0 the folded
   OSi_DequeueItem, owner = 0 and OS_WakeupThread(&mutex->queue), whose
   empty-queue path is folded too (waiters: its generated function). */
void mph_arm9_coverage_02086350(void);
#define M5H_02087128() do { \
    uint32_t _sp = R_13, _cnt; \
    if (!M5H_IRQ_LEAF_OK()) break; \
    M5H_WR(_sp - 12u, R_4); M5H_WR(_sp - 8u, R_5); M5H_WR(_sp - 4u, R_14); R_13 = _sp - 16u; R_5 = R_0; _lc += 4u + 1u + 1u; \
    M5H_DISABLE_IRQ(0x02087138u); \
    R_1 = M5H_RD(0x02087194u); R_4 = R_0; R_0 = M5H_RD(R_1 + 4u); R_1 = M5H_RD(R_5 + 8u); M5H_CMP(R_1, R_0); \
    _lc += 2u + 1u + 2u + 2u + 1u + 1u; \
    if (R_1 == R_0) { \
        R_1 = M5H_RD(R_5 + 12u) - 1u; M5H_WR(R_5 + 12u, R_1); R_1 = M5H_RD(R_5 + 12u); M5H_CMP(R_1, 0u); _cnt = R_1; \
        _lc += 2u + 1u + 2u + 2u + 1u + 1u; \
        if (_cnt == 0u) { \
            R_1 = R_5; _lc += 1u; \
            M5H_ENTER(0x02087024u, 0x02087170u); M5H_DEQ_BODY(); M5H_LEAVE(0x02087170u); \
            R_1 = 0u; R_0 = R_5; M5H_WR(R_5 + 8u, 0u); _lc += 1u + 1u + 2u; \
            M5H_ENTER(0x02086384u, 0x02087180u); \
            if (M5H_RD(R_0) != 0u) { /* waiters: OS_WakeupThread's generated body (it polls again: no-op) */ \
                M5N_SP(); mph_arm9_coverage_02086350(); M5N_RLC(); if (runtime_unwinding()) return; \
                if (R_15 != 0x02087180u) { runtime_call_cancel_return(0x02087180u); return; } \
            } else { \
                uint32_t _ws = R_13, _w4 = R_4, _w5 = R_5; \
                M5H_WR(_ws - 20u, R_4); M5H_WR(_ws - 16u, R_5); M5H_WR(_ws - 12u, R_6); M5H_WR(_ws - 8u, g_cpu.R[7]); M5H_WR(_ws - 4u, R_14); \
                R_13 = _ws - 24u; R_5 = R_0; _lc += 6u + 1u + 1u; \
                M5H_DISABLE_IRQ(0x02086394u); \
                R_1 = M5H_RD(R_5); R_4 = R_0; M5H_CMP(R_1, 0u); _lc += 2u + 1u + 1u + 1u; \
                R_0 = R_4; _lc += 1u; \
                M5H_RESTORE_IRQ(0x020863F8u); \
                R_13 += 4u; R_4 = M5H_RD(R_13); R_5 = M5H_RD(R_13 + 4u); R_6 = M5H_RD(R_13 + 8u); \
                (void)M5H_RD(R_13 + 12u); R_14 = M5H_RD(R_13 + 16u); R_13 += 20u; _lc += 1u + 6u; \
                (void)_w4; (void)_w5; \
                M5H_LEAVE(0x02087180u); \
            } \
        } /* else bne 0x02087180 (counted above) */ \
    } /* else bne 0x02087180 (counted above) */ \
    R_0 = R_4; _lc += 1u; \
    M5H_RESTORE_IRQ(0x02087188u); \
    R_13 += 4u; R_4 = M5H_RD(R_13); R_5 = M5H_RD(R_13 + 4u); R_14 = M5H_RD(R_13 + 8u); R_13 += 12u; _lc += 1u + 4u + 1u; \
    M5H_BX_LR(); } while (0)

/* 01FF8C2C_BODY 01FF8C2C..01FF8E24: generated by tools/hand_gen.py from mph_arm9_afunc_01FF8C2C (127 instructions) */
#define M5H_01FF8C2C_BODY() do { \
    { uint32_t _b = R_13 - 32u; bus_write_u32((_b + 0u) & ~3u, R_4); bus_write_u32((_b + 4u) & ~3u, R_5); bus_write_u32((_b + 8u) & ~3u, R_6); bus_write_u32((_b + 12u) & ~3u, R_7); bus_write_u32((_b + 16u) & ~3u, R_8); bus_write_u32((_b + 20u) & ~3u, R_9); bus_write_u32((_b + 24u) & ~3u, R_10); bus_write_u32((_b + 28u) & ~3u, R_14); R_13 = _b; } _lc += 9u; \
    R_13 = R_13 - 0x00000030u; _lc += 1u; \
    R_5 = bus_read_u32((R_0 + 0x4u) & ~3u); _lc += 2u; \
    R_3 = bus_read_u32((R_1 + 0xCu) & ~3u); _lc += 2u; \
    R_12 = R_2; _lc += 1u; \
    { uint64_t _p = (uint64_t)((int64_t)(int32_t)R_5 * (int64_t)(int32_t)R_3); R_8 = (uint32_t)_p; R_7 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_6 = bus_read_u32((R_0 + 0x0u) & ~3u); _lc += 2u; \
    R_3 = bus_read_u32((R_1 + 0x0u) & ~3u); _lc += 2u; \
    M5H_CMP(R_12, R_1); _lc += 1u; \
    { uint64_t _p = ((uint64_t)R_7 << 32 | R_8) + (uint64_t)((int64_t)(int32_t)R_6 * (int64_t)(int32_t)R_3); R_8 = (uint32_t)_p; R_7 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_4 = bus_read_u32((R_0 + 0x8u) & ~3u); _lc += 2u; \
    R_3 = bus_read_u32((R_1 + 0x18u) & ~3u); _lc += 2u; \
    if (F_Z) R_2 = R_13 + 0x00000000u; _lc += 1u; \
    { uint64_t _p = ((uint64_t)R_7 << 32 | R_8) + (uint64_t)((int64_t)(int32_t)R_4 * (int64_t)(int32_t)R_3); R_8 = (uint32_t)_p; R_7 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_3 = (R_8 >> 12); _lc += 1u; \
    R_3 = R_3 | (R_7 << 20); _lc += 1u; \
    bus_write_u32((R_2 + 0x0u) & ~3u, R_3); _lc += 2u; \
    R_3 = bus_read_u32((R_1 + 0x10u) & ~3u); _lc += 2u; \
    R_7 = bus_read_u32((R_1 + 0x4u) & ~3u); _lc += 2u; \
    { uint64_t _p = (uint64_t)((int64_t)(int32_t)R_5 * (int64_t)(int32_t)R_3); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_8 << 32 | R_9) + (uint64_t)((int64_t)(int32_t)R_6 * (int64_t)(int32_t)R_7); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_3 = bus_read_u32((R_1 + 0x1Cu) & ~3u); _lc += 2u; \
    R_14 = R_13 + 0x00000000u; _lc += 1u; \
    { uint64_t _p = ((uint64_t)R_8 << 32 | R_9) + (uint64_t)((int64_t)(int32_t)R_4 * (int64_t)(int32_t)R_3); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_3 = (R_9 >> 12); _lc += 1u; \
    R_3 = R_3 | (R_8 << 20); _lc += 1u; \
    bus_write_u32((R_2 + 0x4u) & ~3u, R_3); _lc += 2u; \
    R_3 = bus_read_u32((R_1 + 0x14u) & ~3u); _lc += 2u; \
    R_7 = bus_read_u32((R_1 + 0x8u) & ~3u); _lc += 2u; \
    { uint64_t _p = (uint64_t)((int64_t)(int32_t)R_5 * (int64_t)(int32_t)R_3); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_8 << 32 | R_9) + (uint64_t)((int64_t)(int32_t)R_6 * (int64_t)(int32_t)R_7); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_6 = bus_read_u32((R_1 + 0x20u) & ~3u); _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_8 << 32 | R_9) + (uint64_t)((int64_t)(int32_t)R_4 * (int64_t)(int32_t)R_6); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_4 = (R_9 >> 12); _lc += 1u; \
    R_4 = R_4 | (R_8 << 20); _lc += 1u; \
    bus_write_u32((R_2 + 0x8u) & ~3u, R_4); _lc += 2u; \
    R_4 = bus_read_u32((R_0 + 0x10u) & ~3u); _lc += 2u; \
    R_5 = bus_read_u32((R_0 + 0xCu) & ~3u); _lc += 2u; \
    { uint64_t _p = (uint64_t)((int64_t)(int32_t)R_4 * (int64_t)(int32_t)R_3); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_8 << 32 | R_9) + (uint64_t)((int64_t)(int32_t)R_5 * (int64_t)(int32_t)R_7); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_3 = bus_read_u32((R_0 + 0x14u) & ~3u); _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_8 << 32 | R_9) + (uint64_t)((int64_t)(int32_t)R_3 * (int64_t)(int32_t)R_6); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_6 = (R_9 >> 12); _lc += 1u; \
    R_6 = R_6 | (R_8 << 20); _lc += 1u; \
    bus_write_u32((R_2 + 0x14u) & ~3u, R_6); _lc += 2u; \
    R_6 = bus_read_u32((R_1 + 0x10u) & ~3u); _lc += 2u; \
    R_7 = bus_read_u32((R_1 + 0x4u) & ~3u); _lc += 2u; \
    { uint64_t _p = (uint64_t)((int64_t)(int32_t)R_4 * (int64_t)(int32_t)R_6); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_8 << 32 | R_9) + (uint64_t)((int64_t)(int32_t)R_5 * (int64_t)(int32_t)R_7); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_6 = bus_read_u32((R_1 + 0x1Cu) & ~3u); _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_8 << 32 | R_9) + (uint64_t)((int64_t)(int32_t)R_3 * (int64_t)(int32_t)R_6); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_6 = (R_9 >> 12); _lc += 1u; \
    R_6 = R_6 | (R_8 << 20); _lc += 1u; \
    bus_write_u32((R_2 + 0x10u) & ~3u, R_6); _lc += 2u; \
    R_7 = bus_read_u32((R_1 + 0xCu) & ~3u); _lc += 2u; \
    R_8 = bus_read_u32((R_1 + 0x0u) & ~3u); _lc += 2u; \
    { uint64_t _p = (uint64_t)((int64_t)(int32_t)R_4 * (int64_t)(int32_t)R_7); R_10 = (uint32_t)_p; R_9 = (uint32_t)(_p >> 32); } _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_9 << 32 | R_10) + (uint64_t)((int64_t)(int32_t)R_5 * (int64_t)(int32_t)R_8); R_10 = (uint32_t)_p; R_9 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_6 = bus_read_u32((R_1 + 0x18u) & ~3u); _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_9 << 32 | R_10) + (uint64_t)((int64_t)(int32_t)R_3 * (int64_t)(int32_t)R_6); R_10 = (uint32_t)_p; R_9 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_3 = (R_10 >> 12); _lc += 1u; \
    R_3 = R_3 | (R_9 << 20); _lc += 1u; \
    bus_write_u32((R_2 + 0xCu) & ~3u, R_3); _lc += 2u; \
    R_4 = bus_read_u32((R_0 + 0x1Cu) & ~3u); _lc += 2u; \
    R_5 = bus_read_u32((R_0 + 0x18u) & ~3u); _lc += 2u; \
    { uint64_t _p = (uint64_t)((int64_t)(int32_t)R_4 * (int64_t)(int32_t)R_7); R_9 = (uint32_t)_p; R_7 = (uint32_t)(_p >> 32); } _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_7 << 32 | R_9) + (uint64_t)((int64_t)(int32_t)R_5 * (int64_t)(int32_t)R_8); R_9 = (uint32_t)_p; R_7 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_3 = bus_read_u32((R_0 + 0x20u) & ~3u); _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_7 << 32 | R_9) + (uint64_t)((int64_t)(int32_t)R_3 * (int64_t)(int32_t)R_6); R_9 = (uint32_t)_p; R_7 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_6 = (R_9 >> 12); _lc += 1u; \
    R_6 = R_6 | (R_7 << 20); _lc += 1u; \
    bus_write_u32((R_2 + 0x18u) & ~3u, R_6); _lc += 2u; \
    R_6 = bus_read_u32((R_1 + 0x10u) & ~3u); _lc += 2u; \
    R_7 = bus_read_u32((R_1 + 0x4u) & ~3u); _lc += 2u; \
    { uint64_t _p = (uint64_t)((int64_t)(int32_t)R_4 * (int64_t)(int32_t)R_6); R_9 = (uint32_t)_p; R_6 = (uint32_t)(_p >> 32); } _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_6 << 32 | R_9) + (uint64_t)((int64_t)(int32_t)R_5 * (int64_t)(int32_t)R_7); R_9 = (uint32_t)_p; R_6 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_8 = bus_read_u32((R_1 + 0x1Cu) & ~3u); _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_6 << 32 | R_9) + (uint64_t)((int64_t)(int32_t)R_3 * (int64_t)(int32_t)R_8); R_9 = (uint32_t)_p; R_6 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_7 = (R_9 >> 12); _lc += 1u; \
    R_7 = R_7 | (R_6 << 20); _lc += 1u; \
    bus_write_u32((R_2 + 0x1Cu) & ~3u, R_7); _lc += 2u; \
    R_7 = bus_read_u32((R_1 + 0x14u) & ~3u); _lc += 2u; \
    R_6 = bus_read_u32((R_1 + 0x8u) & ~3u); _lc += 2u; \
    { uint64_t _p = (uint64_t)((int64_t)(int32_t)R_4 * (int64_t)(int32_t)R_7); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_8 << 32 | R_9) + (uint64_t)((int64_t)(int32_t)R_5 * (int64_t)(int32_t)R_6); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_5 = bus_read_u32((R_1 + 0x20u) & ~3u); _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_8 << 32 | R_9) + (uint64_t)((int64_t)(int32_t)R_3 * (int64_t)(int32_t)R_5); R_9 = (uint32_t)_p; R_8 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_3 = (R_9 >> 12); _lc += 1u; \
    R_3 = R_3 | (R_8 << 20); _lc += 1u; \
    bus_write_u32((R_2 + 0x20u) & ~3u, R_3); _lc += 2u; \
    R_4 = bus_read_u32((R_0 + 0x28u) & ~3u); _lc += 2u; \
    R_3 = bus_read_u32((R_0 + 0x24u) & ~3u); _lc += 2u; \
    { uint64_t _p = (uint64_t)((int64_t)(int32_t)R_4 * (int64_t)(int32_t)R_7); R_8 = (uint32_t)_p; R_7 = (uint32_t)(_p >> 32); } _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_7 << 32 | R_8) + (uint64_t)((int64_t)(int32_t)R_3 * (int64_t)(int32_t)R_6); R_8 = (uint32_t)_p; R_7 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_0 = bus_read_u32((R_0 + 0x2Cu) & ~3u); _lc += 2u; \
    R_6 = bus_read_u32((R_1 + 0x2Cu) & ~3u); _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_7 << 32 | R_8) + (uint64_t)((int64_t)(int32_t)R_0 * (int64_t)(int32_t)R_5); R_8 = (uint32_t)_p; R_7 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_5 = (R_8 >> 12); _lc += 1u; \
    R_5 = R_5 | (R_7 << 20); _lc += 1u; \
    { uint32_t _x = R_6, _y = R_5, _r = _x + _y; F_N = _r >> 31; F_Z = _r == 0u; F_C = _r < _x; F_V = (~(_x ^ _y) & (_x ^ _r)) >> 31; R_5 = _r; } _lc += 1u; \
    bus_write_u32((R_2 + 0x2Cu) & ~3u, R_5); _lc += 2u; \
    R_5 = bus_read_u32((R_1 + 0x10u) & ~3u); _lc += 2u; \
    R_6 = bus_read_u32((R_1 + 0x4u) & ~3u); _lc += 2u; \
    { uint64_t _p = (uint64_t)((int64_t)(int32_t)R_4 * (int64_t)(int32_t)R_5); R_8 = (uint32_t)_p; R_5 = (uint32_t)(_p >> 32); } _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_5 << 32 | R_8) + (uint64_t)((int64_t)(int32_t)R_3 * (int64_t)(int32_t)R_6); R_8 = (uint32_t)_p; R_5 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_7 = bus_read_u32((R_1 + 0x1Cu) & ~3u); _lc += 2u; \
    R_9 = bus_read_u32((R_1 + 0x28u) & ~3u); _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_5 << 32 | R_8) + (uint64_t)((int64_t)(int32_t)R_0 * (int64_t)(int32_t)R_7); R_8 = (uint32_t)_p; R_5 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_6 = (R_8 >> 12); _lc += 1u; \
    R_6 = R_6 | (R_5 << 20); _lc += 1u; \
    { uint32_t _x = R_9, _y = R_6, _r = _x + _y; F_N = _r >> 31; F_Z = _r == 0u; F_C = _r < _x; F_V = (~(_x ^ _y) & (_x ^ _r)) >> 31; R_5 = _r; } _lc += 1u; \
    bus_write_u32((R_2 + 0x28u) & ~3u, R_5); _lc += 2u; \
    R_8 = bus_read_u32((R_1 + 0x24u) & ~3u); _lc += 2u; \
    R_6 = bus_read_u32((R_1 + 0x18u) & ~3u); _lc += 2u; \
    R_5 = bus_read_u32((R_1 + 0x0u) & ~3u); _lc += 2u; \
    R_1 = bus_read_u32((R_1 + 0xCu) & ~3u); _lc += 2u; \
    { uint64_t _p = (uint64_t)((int64_t)(int32_t)R_4 * (int64_t)(int32_t)R_1); R_7 = (uint32_t)_p; R_1 = (uint32_t)(_p >> 32); } _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_1 << 32 | R_7) + (uint64_t)((int64_t)(int32_t)R_3 * (int64_t)(int32_t)R_5); R_7 = (uint32_t)_p; R_1 = (uint32_t)(_p >> 32); } _lc += 2u; \
    { uint64_t _p = ((uint64_t)R_1 << 32 | R_7) + (uint64_t)((int64_t)(int32_t)R_0 * (int64_t)(int32_t)R_6); R_7 = (uint32_t)_p; R_1 = (uint32_t)(_p >> 32); } _lc += 2u; \
    R_0 = (R_7 >> 12); _lc += 1u; \
    R_0 = R_0 | (R_1 << 20); _lc += 1u; \
    { uint32_t _x = R_8, _y = R_0, _r = _x + _y; F_N = _r >> 31; F_Z = _r == 0u; F_C = _r < _x; F_V = (~(_x ^ _y) & (_x ^ _r)) >> 31; R_0 = _r; } _lc += 1u; \
    M5H_CMP(R_2, R_14); _lc += 1u; \
    bus_write_u32((R_2 + 0x24u) & ~3u, R_0); _lc += 2u; \
    if (!F_Z) R_13 = R_13 + 0x00000030u; _lc += 1u; \
    if (!F_Z) { { uint32_t _b = R_13; R_4 = bus_read_u32((_b + 0u) & ~3u); R_5 = bus_read_u32((_b + 4u) & ~3u); R_6 = bus_read_u32((_b + 8u) & ~3u); R_7 = bus_read_u32((_b + 12u) & ~3u); R_8 = bus_read_u32((_b + 16u) & ~3u); R_9 = bus_read_u32((_b + 20u) & ~3u); R_10 = bus_read_u32((_b + 24u) & ~3u); R_14 = bus_read_u32((_b + 28u) & ~3u); R_13 = _b + 32u; } _lc += 9u; } else _lc += 1u; \
    if (!F_Z) { _lc += 1u; M5H_BX_LR(); } \
    _lc += 1u; \
    } while (0)
/* 01FF8C2C MTX_Concat43(a r0, b r1, ab r2), ITCM: 4x3 fixed-point product.
   ab == b goes through a stack temporary and a copy: the generated code. */
#define M5H_01FF8C2C() do { if (R_2 == R_1) break; M5H_01FF8C2C_BODY(); } while (0)

#endif
