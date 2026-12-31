/**
 * @file        tests/unit/gpu/finite_value_tracker_test.cpp
 * @brief       Which register components a pixel shader's instructions may leave infinite or NaN.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "rex_test.h"

#include <initializer_list>

#include <rex/types.h>
#include <rex/xenos/ucode.h>

#include "gpu/xenos/pipeline/shader/finite_value_tracker.h"

namespace {

using rex::u32;
using rex::gpu::FiniteValueTracker;
using rex::gpu::InstructionOperand;
using rex::gpu::InstructionResult;
using rex::gpu::InstructionStorageAddressingMode;
using rex::gpu::InstructionStorageSource;
using rex::gpu::InstructionStorageTarget;
using rex::gpu::ParsedALUInstruction;
using rex::gpu::ParsedTextureFetchInstruction;
using rex::gpu::SwizzleSource;
using rex::xenos::ucode::AluScalarOpcode;
using rex::xenos::ucode::AluVectorOpcode;
using rex::xenos::ucode::FetchOpcode;

InstructionOperand Register(u32 index) {
  InstructionOperand operand;
  operand.storage_index = index;
  return operand;
}

/** One component of a register, replicated. */
InstructionOperand Component(u32 index, SwizzleSource component) {
  InstructionOperand operand = Register(index);
  operand.component_count = 1;
  operand.components[0] = component;
  return operand;
}

InstructionOperand Constant(u32 index) {
  InstructionOperand operand = Register(index);
  operand.storage_source = InstructionStorageSource::kConstantFloat;
  return operand;
}

InstructionResult To(u32 index, u32 write_mask) {
  InstructionResult result;
  result.storage_target = InstructionStorageTarget::kRegister;
  result.storage_index = index;
  result.original_write_mask = write_mask;
  return result;
}

ParsedALUInstruction Vector(AluVectorOpcode opcode, InstructionResult result,
                            std::initializer_list<InstructionOperand> operands) {
  ParsedALUInstruction instr;
  instr.vector_opcode = opcode;
  instr.vector_and_constant_result = result;
  for (const InstructionOperand& operand : operands) {
    instr.vector_operands[instr.vector_operand_count++] = operand;
  }
  instr.scalar_opcode = AluScalarOpcode::kRetainPrev;
  return instr;
}

ParsedALUInstruction Scalar(AluScalarOpcode opcode, InstructionResult result,
                            std::initializer_list<InstructionOperand> operands) {
  ParsedALUInstruction instr;
  instr.scalar_opcode = opcode;
  instr.scalar_result = result;
  for (const InstructionOperand& operand : operands) {
    instr.scalar_operands[instr.scalar_operand_count++] = operand;
  }
  return instr;
}

/** The components of a register that may be non finite, as a mask. */
u32 NonFinite(const FiniteValueTracker& tracker, u32 index) {
  u32 mask = 0;
  for (u32 i = 0; i < 4; ++i) {
    mask |= u32{tracker.MayBeNonFinite(Register(index), i)} << i;
  }
  return mask;
}

FiniteValueTracker NewTracker() {
  FiniteValueTracker tracker;
  tracker.Reset();
  return tracker;
}

constexpr u32 kXYZ = 0b0111;
constexpr u32 kW = 0b1000;

}  // namespace

REX_TEST_CASE("Interpolators, constants and what is computed from them are finite", "[gpu]") {
  FiniteValueTracker tracker = NewTracker();
  tracker.Process(
      Vector(AluVectorOpcode::kMad, To(1, 0b1111), {Register(0), Constant(3), Register(2)}), false);
  CHECK(NonFinite(tracker, 0) == 0);
  CHECK(NonFinite(tracker, 1) == 0);
  CHECK_FALSE(tracker.MayBeNonFinite(Constant(3), 0));
  CHECK_FALSE(tracker.MayPreviousScalarBeNonFinite());
}

REX_TEST_CASE("Reciprocals, logarithms and exponentials may be non finite and pass it on",
              "[gpu]") {
  for (AluScalarOpcode opcode :
       {AluScalarOpcode::kRcp, AluScalarOpcode::kRcpc, AluScalarOpcode::kRcpf,
        AluScalarOpcode::kRsq, AluScalarOpcode::kRsqc, AluScalarOpcode::kRsqf,
        AluScalarOpcode::kLog, AluScalarOpcode::kLogc, AluScalarOpcode::kExp}) {
    FiniteValueTracker tracker = NewTracker();
    tracker.Process(Scalar(opcode, To(1, kW), {Component(0, SwizzleSource::kX)}), false);
    CHECK(NonFinite(tracker, 1) == kW);
    CHECK(tracker.MayPreviousScalarBeNonFinite());
    tracker.Process(Vector(AluVectorOpcode::kMul, To(2, 0b0011),
                           {Register(0), Component(1, SwizzleSource::kW)}),
                    false);
    CHECK(NonFinite(tracker, 2) == 0b0011);
    // Written again with a finite value.
    tracker.Process(Vector(AluVectorOpcode::kAdd, To(2, 0b0001), {Register(0), Register(0)}),
                    false);
    CHECK(NonFinite(tracker, 2) == 0b0010);
  }
}

REX_TEST_CASE("A square root is finite only of what cannot be negative", "[gpu]") {
  FiniteValueTracker tracker = NewTracker();
  InstructionOperand operand = Component(0, SwizzleSource::kX);
  tracker.Process(Scalar(AluScalarOpcode::kSqrt, To(1, 0b0001), {operand}), false);
  operand.is_absolute_value = true;
  tracker.Process(Scalar(AluScalarOpcode::kSqrt, To(1, 0b0010), {operand}), false);
  operand.is_negated = true;
  tracker.Process(Scalar(AluScalarOpcode::kSqrt, To(1, 0b0100), {operand}), false);
  CHECK(NonFinite(tracker, 1) == 0b0101);
}

REX_TEST_CASE("A saturated result is finite", "[gpu]") {
  FiniteValueTracker tracker = NewTracker();
  InstructionResult result = To(1, 0b0001);
  result.is_clamped = true;
  tracker.Process(Scalar(AluScalarOpcode::kRcp, result, {Component(0, SwizzleSource::kX)}), false);
  CHECK(NonFinite(tracker, 1) == 0);
  // ps is the result before the clamp.
  CHECK(tracker.MayPreviousScalarBeNonFinite());
}

REX_TEST_CASE("A vector times the reciprocal of its own length is finite", "[gpu]") {
  FiniteValueTracker tracker = NewTracker();
  tracker.Process(Vector(AluVectorOpcode::kDp3, To(1, kW), {Register(0), Register(0)}), false);
  tracker.Process(Scalar(AluScalarOpcode::kRsq, To(1, kW), {Component(1, SwizzleSource::kW)}),
                  false);
  CHECK(NonFinite(tracker, 1) == kW);
  const auto normalize = [&](u32 from) {
    tracker.Process(Vector(AluVectorOpcode::kMul, To(2, 0b1111),
                           {Register(from), Component(1, SwizzleSource::kW)}),
                    false);
    return NonFinite(tracker, 2);
  };
  // w was not in the dot product.
  CHECK(normalize(0) == kW);
  // Another vector.
  CHECK(normalize(3) == 0b1111);
  // A copy of the vector is the vector, until it changes.
  tracker.Process(Vector(AluVectorOpcode::kMax, To(4, kXYZ), {Register(0), Register(0)}), false);
  CHECK(normalize(4) == kW);
  tracker.Process(Vector(AluVectorOpcode::kAdd, To(4, 0b0001), {Register(4), Register(3)}), false);
  CHECK(normalize(4) == (kW | 0b0001));
}

REX_TEST_CASE("The reciprocal length carried by ps normalizes as well", "[gpu]") {
  FiniteValueTracker tracker = NewTracker();
  tracker.Process(Vector(AluVectorOpcode::kDp3, To(1, 0b0001), {Register(0), Register(0)}), false);
  tracker.Process(Scalar(AluScalarOpcode::kRsq, {}, {Component(1, SwizzleSource::kX)}), false);
  ParsedALUInstruction muls_prev =
      Scalar(AluScalarOpcode::kMulsPrev, To(2, 0b0001), {Component(0, SwizzleSource::kY)});
  tracker.Process(muls_prev, false);
  CHECK(NonFinite(tracker, 2) == 0);
  // ps is now that product, no longer the reciprocal length.
  tracker.Process(Scalar(AluScalarOpcode::kRsq, {}, {Component(1, SwizzleSource::kX)}), false);
  muls_prev.scalar_operands[0] = Component(3, SwizzleSource::kY);
  tracker.Process(muls_prev, false);
  CHECK(NonFinite(tracker, 2) == 0b0001);
}

REX_TEST_CASE("The dot product of two different vectors is no squared length", "[gpu]") {
  FiniteValueTracker tracker = NewTracker();
  InstructionOperand negated = Register(0);
  negated.is_negated = true;
  for (const InstructionOperand& other : {Register(3), negated}) {
    tracker.Process(Vector(AluVectorOpcode::kDp3, To(1, kW), {Register(0), other}), false);
    tracker.Process(Scalar(AluScalarOpcode::kRsq, To(1, kW), {Component(1, SwizzleSource::kW)}),
                    false);
    tracker.Process(
        Vector(AluVectorOpcode::kMul, To(2, kXYZ), {Register(0), Component(1, SwizzleSource::kW)}),
        false);
    CHECK(NonFinite(tracker, 2) == kXYZ);
  }
}

REX_TEST_CASE("A result that may not be written keeps what was there", "[gpu]") {
  FiniteValueTracker tracker = NewTracker();
  tracker.Process(Scalar(AluScalarOpcode::kRcp, To(1, 0b0001), {Component(0, SwizzleSource::kX)}),
                  true);
  CHECK(NonFinite(tracker, 1) == 0b0001);
  CHECK(tracker.MayPreviousScalarBeNonFinite());
  tracker.Process(Vector(AluVectorOpcode::kAdd, To(1, 0b0001), {Register(0), Register(0)}), true);
  CHECK(NonFinite(tracker, 1) == 0b0001);
  tracker.Process(Vector(AluVectorOpcode::kAdd, To(1, 0b0001), {Register(0), Register(0)}), false);
  CHECK(NonFinite(tracker, 1) == 0);
}

REX_TEST_CASE("Both operations of an instruction read before either writes", "[gpu]") {
  // mul r1.x, r0, r0 + rcp r0.x, r0.x: the product is of the old r0.
  FiniteValueTracker tracker = NewTracker();
  ParsedALUInstruction instr =
      Vector(AluVectorOpcode::kMul, To(1, 0b0001), {Register(0), Register(0)});
  instr.scalar_opcode = AluScalarOpcode::kRcp;
  instr.scalar_result = To(0, 0b0001);
  instr.scalar_operands[instr.scalar_operand_count++] = Component(0, SwizzleSource::kX);
  tracker.Process(instr, false);
  CHECK(NonFinite(tracker, 0) == 0b0001);
  CHECK(NonFinite(tracker, 1) == 0);
}

REX_TEST_CASE("Loop relative registers may be any register", "[gpu]") {
  FiniteValueTracker tracker = NewTracker();
  InstructionOperand relative = Register(5);
  relative.storage_addressing_mode = InstructionStorageAddressingMode::kLoopRelative;
  CHECK_FALSE(tracker.MayBeNonFinite(relative, 0));
  InstructionResult result = To(5, 0b0001);
  result.storage_addressing_mode = InstructionStorageAddressingMode::kLoopRelative;
  tracker.Process(Scalar(AluScalarOpcode::kRcp, result, {Component(0, SwizzleSource::kX)}), false);
  CHECK(NonFinite(tracker, 0) == 0b0001);
  CHECK(NonFinite(tracker, 63) == 0b0001);
  CHECK(tracker.MayBeNonFinite(relative, 1));
}

REX_TEST_CASE("Texels are finite, a computed LOD may not be", "[gpu]") {
  FiniteValueTracker tracker = NewTracker();
  tracker.Process(Scalar(AluScalarOpcode::kRcp, To(1, 0b1111), {Component(0, SwizzleSource::kX)}),
                  false);
  ParsedTextureFetchInstruction fetch;
  fetch.opcode = FetchOpcode::kTextureFetch;
  fetch.result = To(1, 0b1111);
  tracker.Process(fetch, false);
  CHECK(NonFinite(tracker, 1) == 0);
  fetch.opcode = FetchOpcode::kGetTextureComputedLOD;
  tracker.Process(fetch, false);
  CHECK(NonFinite(tracker, 1) == 0b1111);
}
