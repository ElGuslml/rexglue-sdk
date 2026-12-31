/**
 * @file        tests/unit/gpu/draw_extent_estimator_test.cpp
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "rex_test.h"

#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <memory>
#include <optional>
#include <vector>

#include <rex/settings_registry.h>
#include <rex/string/text.h>
#include <rex/types.h>
#include <rex/xenos/register.h>
#include <rex/xenos/ucode.h>

#include "gpu/xenos/draw_extent_estimator.h"
#include "gpu/xenos/pipeline/shader/shader.h"
#include "gpu/xenos/xenos_settings.h"
#include "fake_title_context.h"
#include "test_memory.h"

namespace {

using Catch::Approx;
using rex::f32;
using rex::f64;
using rex::u32;
using rex::u64;

class AnalyzedShader final : public rex::gpu::Shader {
 public:
  using Shader::Shader;

 protected:
  std::unique_ptr<Translation> CreateTranslationInstance(u64 modification) override {
    return std::make_unique<Translation>(*this, modification);
  }
};

struct XenosOwner : rex::gpu::XenosSettings {
  XenosOwner() { REQUIRE(REX_SETTINGS().Register(*this)); }
  ~XenosOwner() { REX_SETTINGS().Unregister(*this); }
};

struct Vertex {
  f32 x, y, u, v;
};
using Quad = std::array<Vertex, 4>;

constexpr u32 kWidth = 640;
constexpr u32 kHeight = 320;

/** A strip over the whole target, counterclockwise as seen, its coordinates 0 to 1. */
constexpr Quad kWholeTarget{{{0, 0, 0, 0}, {0, 320, 0, 1}, {640, 0, 1, 0}, {640, 320, 1, 1}}};

/** Fetches 4 floats, x and y to the position (already on the target), the others to o0's xy. */
std::vector<u32> PassThroughProgram() {
  using rex::xenos::ucode::AllocType;
  using rex::xenos::ucode::ControlFlowOpcode;
  auto exec = [](ControlFlowOpcode opcode, u32 address, bool fetch) {
    return u64{address} | (u64{1} << 12) | (u64{fetch} << 16) |
           (u64{std::to_underlying(opcode)} << 44);
  };
  auto alloc = [](AllocType type) {
    return (u64{std::to_underlying(type)} << 41) |
           (u64{std::to_underlying(ControlFlowOpcode::kAlloc)} << 44);
  };
  const std::array<u64, 6> control_flow{
      exec(ControlFlowOpcode::kExec, 3, true),  alloc(AllocType::kVsPosition),
      exec(ControlFlowOpcode::kExec, 4, false), alloc(AllocType::kVsInterpolators),
      exec(ControlFlowOpcode::kExecEnd, 5, false), 0};
  std::vector<u32> ucode;
  for (size_t i = 0; i < control_flow.size(); i += 2) {
    ucode.push_back(static_cast<u32>(control_flow[i]));
    ucode.push_back(static_cast<u32>((control_flow[i] >> 32) & 0xFFFF) |
                    static_cast<u32>(control_flow[i + 1] << 16));
    ucode.push_back(static_cast<u32>(control_flow[i + 1] >> 16));
  }
  // vfetch r1.xyzw, r0.x, vf0
  ucode.push_back((1 << 12) | (1 << 19));
  ucode.push_back(0b011'010'001'000 | (1 << 12) | (1 << 13) |
                  (std::to_underlying(rex::xenos::VertexFormat::k_32_32_32_32_FLOAT) << 16));
  ucode.push_back(4);
  // max oPos, r1, r1 and max o0.xy, r1.zw, r1.zw, with no scalar operation.
  constexpr u32 kNoScalar = std::to_underlying(rex::xenos::ucode::AluScalarOpcode::kRetainPrev)
                            << 26;
  constexpr u32 kMaxOfR1 = (1 << 8) | (1 << 16) |
                           (std::to_underlying(rex::xenos::ucode::AluVectorOpcode::kMax) << 24) |
                           (0b111u << 29);
  ucode.insert(ucode.end(), {62 | (1 << 15) | (0b1111 << 16) | kNoScalar, 0, kMaxOfR1});
  ucode.insert(ucode.end(),
               {0 | (1 << 15) | (0b0011 << 16) | kNoScalar, (0b1010 << 8) | (0b1010 << 16), kMaxOfR1});
  return ucode;
}

struct Result {
  bool covered = false;
  rex::gpu::DrawExtentEstimator::CoverageRectangle rectangle{};
  bool has_coordinates = false;
  std::array<f64, 4> coordinates{};
};

/** Draws the quad as a strip without clipping, with the given PA_SU_SC_MODE_CNTL. */
Result Estimate(const Quad& quad, u32 mode, bool check_facing) {
  using rex::xenos::Register;
  constexpr u32 kVertexAddress = 0x1000;
  auto& memory = rex::test::GetTestMemory();
  std::memcpy(memory.TranslatePhysical<void*>(kVertexAddress), quad.data(), sizeof(quad));

  auto registers = std::make_unique<rex::xenos::RegisterFile>();
  auto& regs = *registers;
  rex::xenos::VertexFetch fetch{};
  fetch.type = rex::xenos::FetchConstantType::kVertex;
  fetch.address = kVertexAddress >> 2;
  fetch.endian = rex::xenos::Endian::kNone;
  fetch.size = sizeof(quad) / sizeof(u32);
  regs[Register::SHADER_CONSTANT_FETCH_00_0] = fetch.dword_0;
  regs[Register::SHADER_CONSTANT_FETCH_00_1] = fetch.dword_1;
  rex::xenos::reg::VGT_DRAW_INITIATOR initiator{};
  initiator.prim_type = rex::xenos::PrimitiveType::kTriangleStrip;
  initiator.source_select = rex::xenos::SourceSelect::kAutoIndex;
  initiator.num_indices = 4;
  regs[Register::VGT_DRAW_INITIATOR] = initiator.value;
  regs[Register::VGT_MAX_VTX_INDX] = 0xFFFFFF;
  rex::xenos::reg::PA_CL_CLIP_CNTL clip{};
  clip.clip_disable = 1;
  regs[Register::PA_CL_CLIP_CNTL] = clip.value;
  rex::xenos::reg::PA_CL_VTE_CNTL transform{};
  transform.vtx_xy_fmt = 1;
  regs[Register::PA_CL_VTE_CNTL] = transform.value;
  rex::xenos::reg::PA_SU_VTX_CNTL vertex_control{};
  vertex_control.pix_center = rex::xenos::PixelCenter::kOGLHalf;
  regs[Register::PA_SU_VTX_CNTL] = vertex_control.value;
  regs[Register::PA_SU_SC_MODE_CNTL] = mode;
  regs[Register::PA_SC_WINDOW_SCISSOR_BR] = 0x20002000;
  regs[Register::PA_SC_SCREEN_SCISSOR_BR] = 0x20002000;

  const std::vector<u32> ucode = PassThroughProgram();
  AnalyzedShader shader(rex::xenos::ShaderType::kVertex, 1, ucode.data(), ucode.size(),
                        std::endian::native);
  rex::string::StringBuffer disassembly;
  shader.AnalyzeUcode(disassembly, "");

  XenosOwner settings;
  rex::test::FakeTitleContext title(memory);
  rex::gpu::DrawExtentEstimator estimator(regs, settings, title);
  Result result;
  std::optional<f32> constant_z;
  result.covered = estimator.GetCoverageRectangle(shader, kWidth, kHeight, result.rectangle,
                                                  constant_z, check_facing);
  result.has_coordinates = estimator.GetCoverageCoordinates(0, result.coordinates.data());
  return result;
}

constexpr u32 kCullFront = 0b001;
constexpr u32 kCullBack = 0b010;
constexpr u32 kFrontIsClockwise = 0b100;

}  // namespace

REX_TEST_CASE("A quad over the whole target covers it", "[gpu]") {
  const Result result = Estimate(kWholeTarget, 0, false);
  REQUIRE(result.covered);
  CHECK(result.rectangle.x == 0);
  CHECK(result.rectangle.y == 0);
  CHECK(result.rectangle.width == kWidth);
  CHECK(result.rectangle.height == kHeight);
}

REX_TEST_CASE("Coverage with face culling is proven only by the side shown", "[gpu]") {
  CHECK_FALSE(Estimate(kWholeTarget, kCullBack, false).covered);
  CHECK(Estimate(kWholeTarget, kCullBack, true).covered);
  CHECK_FALSE(Estimate(kWholeTarget, kCullFront, true).covered);
  CHECK_FALSE(Estimate(kWholeTarget, kCullBack | kFrontIsClockwise, true).covered);
  CHECK(Estimate(kWholeTarget, kCullFront | kFrontIsClockwise, true).covered);
  CHECK_FALSE(Estimate(kWholeTarget, kCullFront | kCullBack, true).covered);
  // The same quad the other way round.
  const Quad reversed{kWholeTarget[2], kWholeTarget[3], kWholeTarget[0], kWholeTarget[1]};
  CHECK_FALSE(Estimate(reversed, kCullBack, true).covered);
  CHECK(Estimate(reversed, kCullFront, true).covered);
}

REX_TEST_CASE("The coordinates across a proven rectangle", "[gpu]") {
  SECTION("0 to 1 across the target") {
    const Result result = Estimate(kWholeTarget, kCullBack, true);
    REQUIRE(result.has_coordinates);
    CHECK(result.coordinates[0] == Approx(0.0).margin(1e-9));
    CHECK(result.coordinates[1] == Approx(1.0 / kWidth));
    CHECK(result.coordinates[2] == Approx(0.0).margin(1e-9));
    CHECK(result.coordinates[3] == Approx(1.0 / kHeight));
  }
  SECTION("a part of the target, its coordinates from its own corner") {
    const Result result =
        Estimate({{{320, 160, 0, 0}, {320, 320, 0, 1}, {640, 160, 1, 0}, {640, 320, 1, 1}}}, 0, false);
    REQUIRE(result.has_coordinates);
    CHECK(result.rectangle.x == 320);
    CHECK(result.rectangle.y == 160);
    CHECK(result.coordinates[0] == Approx(-1.0));
    CHECK(result.coordinates[1] == Approx(1.0 / 320));
    CHECK(result.coordinates[2] == Approx(-1.0));
    CHECK(result.coordinates[3] == Approx(1.0 / 160));
  }
  SECTION("turned coordinates are not a rectangle's") {
    CHECK_FALSE(
        Estimate({{{0, 0, 0, 0}, {0, 320, 1, 0}, {640, 0, 0, 1}, {640, 320, 1, 1}}}, 0, false)
            .has_coordinates);
  }
  SECTION("one corner off") {
    CHECK_FALSE(
        Estimate({{{0, 0, 0, 0}, {0, 320, 0, 1}, {640, 0, 1, 0}, {640, 320, 0.9f, 1}}}, 0, false)
            .has_coordinates);
  }
  SECTION("none without a proven rectangle") {
    CHECK_FALSE(Estimate(kWholeTarget, kCullFront, true).has_coordinates);
  }
}
