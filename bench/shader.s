// bump: d[tid] += 1 for one 64-thread wave. gfx803 (Polaris), hand-written,
// no HSA kernel descriptor: raw_bench sets every register itself.
//   s[0:3] = buffer resource (V#), loaded from COMPUTE_USER_DATA_0..3
//   v0     = thread id X (TIDIG_COMP_CNT = 0)
// Build: clang --target=amdgcn-amd-amdhsa -mcpu=gfx803 -x assembler -c shader.s -o shader.o
// raw_bench reads the .text section out of shader.o at run time.
.text
.globl bump
.p2align 8
bump:
    v_lshlrev_b32 v1, 2, v0                       // byte offset = tid * 4
    buffer_load_dword v2, v1, s[0:3], 0 offen
    s_waitcnt vmcnt(0)
    v_add_u32 v2, vcc, 1, v2
    buffer_store_dword v2, v1, s[0:3], 0 offen
    s_waitcnt vmcnt(0)
    s_endpgm
