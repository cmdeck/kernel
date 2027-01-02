#pragma once
#include "cmdeck/abi/prelude.h"

#include "keel/array.h"
#include "keel/core.h"
#include "keel/error.h"
#include "keel/result.h"
#include "keel/string.h"

namespace cmdeck {

enum class GpuShaderStage : u8 {
    Vertex = 0,
    Fragment = 1,
    Compute = 2,
};

enum class GpuIrBase : u8 {
    Void = 0,
    Bool = 1,
    Int = 2,
    UInt = 3,
    Float = 4,
    Sampler2D = 5,
    Float64 = 6,
};

struct GpuIrType {
    GpuIrBase base = GpuIrBase::Float;
    u8 comps = 1u;      // 1..4 for scalars/vectors; 4 for mat4 (cols = 4)
    u8 cols = 1u;       // 1 for scalar/vec, 4 for mat4
    u32 array_size = 0u; // 0 = non-array

    [[nodiscard]] constexpr bool is_int_like() const noexcept {
        return base == GpuIrBase::Int || base == GpuIrBase::UInt || base == GpuIrBase::Bool;
    }
    [[nodiscard]] constexpr bool is_matrix() const noexcept { return cols > 1u; }
    [[nodiscard]] constexpr bool is_float() const noexcept { return base == GpuIrBase::Float; }
    [[nodiscard]] constexpr bool is_float64() const noexcept { return base == GpuIrBase::Float64; }
    [[nodiscard]] constexpr bool is_any_float() const noexcept {
        return base == GpuIrBase::Float || base == GpuIrBase::Float64;
    }
};

enum class GpuIrOp : u16 {
    Nop = 0,
    // Constants & Moves
    ImmFloat,
    ImmInt,
    ImmUInt,
    ImmBool,
    Mov,
    ExtractLane,
    InsertLane,

    // Float ALU
    Add,
    Sub,
    Mul,
    Fma,
    Div,
    Mod,
    Neg,
    Abs,
    Min,
    Max,
    Clamp,
    Mix,
    Step,
    Smoothstep,
    Floor,
    Ceil,
    Fract,
    Sqrt,
    Rsq,
    Rcp,
    Exp,
    Exp2,
    Log,
    Log2,
    Pow,
    Sin,
    Cos,
    Tan,
    Atan2,
    Dot,
    Length,
    Normalize,
    Sign,
    Ddx,
    Ddy,

    // Integer & Bitwise ALU
    IAdd,
    ISub,
    IMul,
    IDiv,
    IMod,
    INeg,
    BitAnd,
    BitOr,
    BitXor,
    Shl,
    Shr,

    // Comparisons, Logic, Casts
    CmpEq,
    CmpNe,
    CmpLt,
    CmpLe,
    CmpGt,
    CmpGe,
    And,
    Or,
    Not,
    Select,
    F2I,
    F2U,
    I2F,
    U2F,

    // Shader I/O
    LoadAttrib,
    LoadUniform,
    LoadUniformDynamic,
    LoadVarying,
    LoadFragCoord,
    LoadVertexId,
    LoadInstanceId,
    StorePosition,
    StoreVarying,
    StoreFragColor,

    // Textures
    TexSample2D,
    TexFetch2D,

    // Structured Control Flow
    If,
    Else,
    EndIf,
    Loop,
    Break,
    Continue,
    EndLoop,
    Return,
    Discard,

    // Compute Shader, FP64 Math, FFT, & Quantized Tensor Ops (KeelGpuIr::Compute)
    ImmFloat64,
    F2D,
    D2F,
    BitReverseU32,
    LoadGlobalId,       // aux0 = axis (0=X, 1=Y, 2=Z)
    LoadLocalId,        // aux0 = axis (0=X, 1=Y, 2=Z)
    LoadWorkgroupId,    // aux0 = axis (0=X, 1=Y, 2=Z)
    LoadSubgroupLaneId,
    LoadSubgroupSize,
    LoadPushConstU32,   // aux0 = dword index (0..15)
    BufferLoadU32,      // aux0 = binding slot, src[0] = u32 element index
    BufferLoadU32x4,    // aux0 = binding slot, src[0] = vec4(16B) element index -> uvec4/vec4
    BufferStoreU32,     // aux0 = binding slot, src[0] = u32 element index, src[1] = value
    BufferStoreU32x4,   // aux0 = binding slot, src[0] = vec4(16B) element index, src[1] = uvec4/vec4
    BufferAtomicAddU32, // aux0 = binding slot, src[0] = u32 element index, src[1] = addend -> old value
    SharedLoadU32,      // src[0] = u32 dword index in workgroup SharedMemory
    SharedStoreU32,     // src[0] = u32 dword index, src[1] = 32-bit value
    WorkgroupBarrier,   // Synchronizes all threads + SharedMemory in workgroup (BAR.SYNC)
    MemoryBarrierBuffer,// Global SSBO memory fence (MEMBAR.GPU)
    UnpackF16x2,        // src[0] = packed u32 (lo=fp16_0, hi=fp16_1) -> vec2<f32>
    PackF16x2,          // src[0] = vec2<f32> (or src[0], src[1] scalars) -> packed u32
    IDot4S8,            // dp4a: dot4(i8x4(src[0]), i8x4(src[1])) + i32(src[2]) -> i32
    SubgroupAddF32,     // Warp/wave butterfly sum reduction of f32(src[0])
    SubgroupAddF64,     // Warp/wave butterfly sum reduction of f64(src[0])
    SubgroupMaxF32,     // Warp/wave butterfly max reduction of f32(src[0])
    SubgroupShuffleXor, // src[0] = value, src[1] = lane xor mask
};

inline constexpr u32 kGpuIrNoReg = 0xFFFFFFFFu;
inline constexpr usize kGpuIrMaxSrc = 4u;

struct GpuIrInst {
    GpuIrOp op = GpuIrOp::Nop;
    GpuIrType type{};
    u32 dst = kGpuIrNoReg;
    u32 src[kGpuIrMaxSrc]{kGpuIrNoReg, kGpuIrNoReg, kGpuIrNoReg, kGpuIrNoReg};
    u8 write_mask = 0xFu;
    u8 src_swiz[kGpuIrMaxSrc][4]{
        {0u, 1u, 2u, 3u},
        {0u, 1u, 2u, 3u},
        {0u, 1u, 2u, 3u},
        {0u, 1u, 2u, 3u},
    };
    u8 src_neg = 0u;
    u8 src_abs = 0u;
    u32 aux0 = 0u; // slot / reg index / lane index
    u32 aux1 = 0u; // array size / component / extra
    f32 imm_f = 0.0f;
    f64 imm_d = 0.0;
    i32 imm_i = 0;
};

struct GpuIrAttribDecl {
    String name{};
    u32 location = 0u;
    u32 in_index = 0u;
    u8 components = 4u;
};

struct GpuIrVaryingDecl {
    String name{};
    u32 reg_index = 0u;
    u32 generic_slot = 0u;
    u8 components = 4u;
    bool is_flat = false;
    bool is_int = false;
};

struct GpuIrUniformDecl {
    String name{};
    u32 slot = 0u;
    u32 array_size = 1u;
    u8 components = 4u;
    GpuIrBase base = GpuIrBase::Float;
    u8 cols = 1u; // 4 for mat4 (consumes 4 * array_size vec4 slots)
};

struct GpuIrModule {
    GpuShaderStage stage = GpuShaderStage::Vertex;
    Array<GpuIrAttribDecl> attribs{};
    Array<GpuIrVaryingDecl> varyings{};
    Array<GpuIrUniformDecl> uniforms{};
    Array<GpuIrInst> insts{};
    Array<GpuIrType> vreg_types{};
    u32 const_vec4_count = 0u;
    u32 sampler_count = 0u;
    u32 out_color_count = 1u;
    u32 workgroup_size[3]{1u, 1u, 1u};
    u32 shared_mem_bytes = 0u;
    u32 ssbo_count = 0u;
    u32 push_const_bytes = 0u;
    bool uses_vertex_id = false;
    bool uses_instance_id = false;
    bool uses_frag_coord = false;
    bool uses_discard = false;
    bool uses_derivatives = false;
    bool uses_addr = false;
    bool transcendentals_lowered = false;
    bool scalarized = false;

    [[nodiscard]] u32 alloc_vreg(GpuIrType ty) noexcept {
        const u32 id = as<u32>(vreg_types.size());
        vreg_types.push_back(ty);
        return id;
    }
};

struct GpuIrLiveRange {
    u32 first_def = 0u;
    u32 last_use = 0u;
    bool valid = false;
};

struct GpuIrRegAllocResult {
    Array<GpuIrLiveRange> ranges{};
    Array<u32> vreg_to_phys{};
    u32 phys_regs_used = 0u;
    bool spilled = false;
};

/// Parses GLSL ES 3.0 / 2.0 vertex or fragment shader source into `KeelGpuIr`.
[[nodiscard]] Result<GpuIrModule> glsl_to_gpu_ir(GpuShaderStage stage,
                                                 StringRef source) noexcept;

/// Lowers `Atan2`, `Pow`, `Mod`, `Tan`, `Exp`, `Log` (and optionally `Sin`/`Cos`
/// via Cody-Waite range reduction + minimax polynomial) into elementary ALU ops.
[[nodiscard]] Error lower_transcendentals(GpuIrModule& mod,
                                          bool lower_trig = true) noexcept;

/// Splits vector ALU / compare / select / constant instructions into scalar
/// 1-component instructions suitable for Intel EU, V3D QPU, and Mali ISAs.
[[nodiscard]] Error scalarize_ir(GpuIrModule& mod) noexcept;

/// Performs loop-aware liveness analysis and linear-scan register allocation.
/// Returns `ErrorCode::OutOfRange` if `max_phys_regs` is exceeded (spill detected).
[[nodiscard]] Result<GpuIrRegAllocResult> analyze_liveness_and_alloc_regs(
    const GpuIrModule& mod,
    u32 max_phys_regs
) noexcept;

/// Links matching varying names between VS and FS `GpuIrModule`s so they share
/// identical `generic_slot` indices.
[[nodiscard]] Error link_ir_varyings(GpuIrModule& vs,
                                     GpuIrModule& fs) noexcept;

/// Deterministic host/reference software executor for `GpuShaderStage::Compute` modules.
/// Executes lockstep workgroups with `SharedMemory`, `WorkgroupBarrier`, IEEE-754 `Fma`
/// (`f32` and `f64`), `BitReverseU32`, `UnpackF16x2`/`PackF16x2`, `IDot4S8` (`dp4a`),
/// and warp/subgroup reductions (`subgroup_size`, e.g. 32 for NVIDIA).
[[nodiscard]] Error execute_gpu_ir_compute_host(const GpuIrModule& mod,
                                                const u32 grid_dim[3],
                                                const u32* block_dim_override,
                                                ArrayRef<MutByteRef> ssbos,
                                                ByteRef push_constants,
                                                u32 subgroup_size = 32u,
                                                u32 dynamic_shared_bytes = 0u) noexcept;

} // namespace cmdeck
