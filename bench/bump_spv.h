/* Hand-assembled SPIR-V 1.0 for bump.comp (no glslc needed):
 *   layout(local_size_x=64) in;
 *   buffer B { uint d[]; };   (BufferBlock, set 0, binding 0)
 *   d[gl_GlobalInvocationID.x] += 1;
 * Word layout checked with check_spv.py (word counts chain to the end, ids < bound). */
#pragma once
#include <stdint.h>
#define SPV_OP(wc, op) (((uint32_t)(wc) << 16) | (uint32_t)(op))
static const uint32_t bump_spv[] = {
    0x07230203, 0x00010000, 0, 22, 0,     /* magic, v1.0, generator, bound, schema */
    SPV_OP(2, 17), 1,                     /* OpCapability Shader */
    SPV_OP(3, 14), 0, 1,                  /* OpMemoryModel Logical GLSL450 */
    SPV_OP(6, 15), 5, 1, 0x6E69616D, 0, 2,/* OpEntryPoint GLCompute %1 "main" %2 */
    SPV_OP(6, 16), 1, 17, 64, 1, 1,       /* OpExecutionMode %1 LocalSize 64 1 1 */
    SPV_OP(4, 71), 2, 11, 28,             /* OpDecorate %2 BuiltIn GlobalInvocationId */
    SPV_OP(4, 71), 8, 6, 4,               /* OpDecorate %8 ArrayStride 4 */
    SPV_OP(5, 72), 9, 0, 35, 0,           /* OpMemberDecorate %9 0 Offset 0 */
    SPV_OP(3, 71), 9, 3,                  /* OpDecorate %9 BufferBlock */
    SPV_OP(4, 71), 11, 34, 0,             /* OpDecorate %11 DescriptorSet 0 */
    SPV_OP(4, 71), 11, 33, 0,             /* OpDecorate %11 Binding 0 */
    SPV_OP(2, 19), 3,                     /* %3  = OpTypeVoid */
    SPV_OP(3, 33), 4, 3,                  /* %4  = OpTypeFunction %3 */
    SPV_OP(4, 21), 5, 32, 0,              /* %5  = OpTypeInt 32 0 */
    SPV_OP(4, 23), 6, 5, 3,               /* %6  = OpTypeVector %5 3 */
    SPV_OP(4, 32), 7, 1, 6,               /* %7  = OpTypePointer Input %6 */
    SPV_OP(4, 59), 7, 2, 1,               /* %2  = OpVariable %7 Input */
    SPV_OP(3, 29), 8, 5,                  /* %8  = OpTypeRuntimeArray %5 */
    SPV_OP(3, 30), 9, 8,                  /* %9  = OpTypeStruct %8 */
    SPV_OP(4, 32), 10, 2, 9,              /* %10 = OpTypePointer Uniform %9 */
    SPV_OP(4, 59), 10, 11, 2,             /* %11 = OpVariable %10 Uniform */
    SPV_OP(4, 43), 5, 12, 0,              /* %12 = OpConstant %5 0 */
    SPV_OP(4, 43), 5, 13, 1,              /* %13 = OpConstant %5 1 */
    SPV_OP(4, 32), 14, 1, 5,              /* %14 = OpTypePointer Input %5 */
    SPV_OP(4, 32), 15, 2, 5,              /* %15 = OpTypePointer Uniform %5 */
    SPV_OP(5, 54), 3, 1, 0, 4,            /* %1  = OpFunction %3 None %4 */
    SPV_OP(2, 248), 16,                   /* %16 = OpLabel */
    SPV_OP(5, 65), 14, 17, 2, 12,         /* %17 = OpAccessChain %14 %2 %12 */
    SPV_OP(4, 61), 5, 18, 17,             /* %18 = OpLoad %5 %17 */
    SPV_OP(6, 65), 15, 19, 11, 12, 18,    /* %19 = OpAccessChain %15 %11 %12 %18 */
    SPV_OP(4, 61), 5, 20, 19,             /* %20 = OpLoad %5 %19 */
    SPV_OP(5, 128), 5, 21, 20, 13,        /* %21 = OpIAdd %5 %20 %13 */
    SPV_OP(3, 62), 19, 21,                /* OpStore %19 %21 */
    SPV_OP(1, 253),                       /* OpReturn */
    SPV_OP(1, 56),                        /* OpFunctionEnd */
};
