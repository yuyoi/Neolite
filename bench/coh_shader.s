// coh: dst[gid] = src[n-1-gid] + 1, gid = workgroup_id.x * 64 + thread_id.x. gfx803, hand-written.
// Reading the mirrored index means every workgroup reads data that a far-away
// workgroup (so mostly another CU) wrote in the previous step.
//   s[0:3] = src buffer resource (V#)   COMPUTE_USER_DATA_0..3
//   s[4:7] = dst buffer resource (V#)   COMPUTE_USER_DATA_4..7
//   s8     = n - 1                      COMPUTE_USER_DATA_8
//   s9     = workgroup id x             from the hardware (RSRC2.TGID_X_EN, first SGPR after the 9 user SGPRs)
//   v0     = thread id x
.text
.globl coh
.p2align 8
coh:
    s_lshl_b32 s10, s9, 6
    v_add_u32 v1, vcc, s10, v0                    // gid
    v_sub_u32 v2, vcc, s8, v1                     // n-1-gid
    v_lshlrev_b32 v2, 2, v2                       // src byte offset
    v_lshlrev_b32 v3, 2, v1                       // dst byte offset
    buffer_load_dword v4, v2, s[0:3], 0 offen
    s_waitcnt vmcnt(0)
    v_add_u32 v4, vcc, 1, v4
    buffer_store_dword v4, v3, s[4:7], 0 offen
    s_waitcnt vmcnt(0)
    s_endpgm
