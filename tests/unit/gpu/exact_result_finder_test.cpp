/**
 * @file        tests/unit/gpu/exact_result_finder_test.cpp
 * @brief       Which results of a pixel shader's roots, reciprocals, logarithms and exponentials
 *              have to be rounded as the Xenos rounds them.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "rex_test.h"

#include <initializer_list>
#include <vector>

#include <rex/types.h>
#include <rex/xenos/ucode.h>

#include "gpu/xenos/pipeline/shader/exact_result_finder.h"

namespace {

using rex::u32;
using rex::gpu::ExactResultFinder;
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

using Instruction = ExactResultFinder::Instruction;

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

InstructionResult ToColor(u32 index, u32 write_mask) {
  InstructionResult result = To(index, write_mask);
  result.storage_target = InstructionStorageTarget::kColor;
  return result;
}

Instruction Vector(AluVectorOpcode opcode, InstructionResult result,
                   std::initializer_list<InstructionOperand> operands,
                   bool is_conditional = false) {
  ParsedALUInstruction instr;
  instr.vector_opcode = opcode;
  instr.vector_and_constant_result = result;
  for (const InstructionOperand& operand : operands) {
    instr.vector_operands[instr.vector_operand_count++] = operand;
  }
  instr.scalar_opcode = AluScalarOpcode::kRetainPrev;
  return {instr, is_conditional};
}

Instruction Scalar(AluScalarOpcode opcode, InstructionResult result,
                   std::initializer_list<InstructionOperand> operands) {
  ParsedALUInstruction instr;
  instr.scalar_opcode = opcode;
  instr.scalar_result = result;
  for (const InstructionOperand& operand : operands) {
    instr.scalar_operands[instr.scalar_operand_count++] = operand;
  }
  return {instr, false};
}

Instruction Fetch(u32 destination, InstructionOperand coordinates) {
  ParsedTextureFetchInstruction instr;
  instr.result = To(destination, 0b1111);
  instr.operands[instr.operand_count++] = coordinates;
  return {instr, false};
}

/** rcp r1.w, r0.x, the instruction that the tests ask about. */
Instruction Reciprocal() {
  return Scalar(AluScalarOpcode::kRcp, To(1, 0b1000), {Component(0, SwizzleSource::kX)});
}

/** Whether the reciprocal has to be exact with these instructions after it. */
bool IsReciprocalExact(std::initializer_list<Instruction> following) {
  std::vector<Instruction> instructions{Reciprocal()};
  instructions.insert(instructions.end(), following);
  ExactResultFinder finder;
  finder.Find(instructions);
  return finder.IsScalarResultExact(0);
}

const InstructionOperand kReciprocal = Component(1, SwizzleSource::kW);

constexpr u32 kXYZ = 0b0111;
constexpr u32 kW = 0b1000;

}  // namespace

REX_TEST_CASE("A result that only goes into a color is not exact", "[gpu]") {
  CHECK_FALSE(IsReciprocalExact({}));
  CHECK_FALSE(IsReciprocalExact(
      {Vector(AluVectorOpcode::kMad, To(2, kXYZ), {Register(0), kReciprocal, Constant(1)}),
       Vector(AluVectorOpcode::kDp3, To(3, kXYZ), {Register(2), Register(2)}),
       Vector(AluVectorOpcode::kMax, ToColor(0, kXYZ), {Register(3), Constant(2)})}));
}

REX_TEST_CASE("The alpha of the first color is exact, for the alpha test", "[gpu]") {
  CHECK(IsReciprocalExact(
      {Vector(AluVectorOpcode::kMul, ToColor(0, kW), {Register(0), kReciprocal})}));
  CHECK_FALSE(IsReciprocalExact(
      {Vector(AluVectorOpcode::kMul, ToColor(1, kW), {Register(0), kReciprocal})}));
}

REX_TEST_CASE("What a step or a comparison reads is exact", "[gpu]") {
  for (AluVectorOpcode opcode :
       {AluVectorOpcode::kFloor, AluVectorOpcode::kTrunc, AluVectorOpcode::kFrc}) {
    CHECK(IsReciprocalExact({Vector(opcode, To(2, 0b0001), {kReciprocal})}));
    // Through a product.
    CHECK(
        IsReciprocalExact({Vector(AluVectorOpcode::kMul, To(2, 0b0010), {Register(0), kReciprocal}),
                           Vector(opcode, To(3, 0b0001), {Component(2, SwizzleSource::kY)})}));
  }
  for (AluVectorOpcode opcode : {AluVectorOpcode::kSgt, AluVectorOpcode::kSeq,
                                 AluVectorOpcode::kKillGt, AluVectorOpcode::kMaxA}) {
    CHECK(IsReciprocalExact({Vector(opcode, To(2, 0b0001), {Register(0), kReciprocal})}));
  }
  for (AluScalarOpcode opcode : {AluScalarOpcode::kFloors, AluScalarOpcode::kSges,
                                 AluScalarOpcode::kSetpGt, AluScalarOpcode::kKillsEq}) {
    CHECK(IsReciprocalExact({Scalar(opcode, To(2, 0b0001), {kReciprocal})}));
  }
}

REX_TEST_CASE("A selection is exact in its condition, not in what it selects", "[gpu]") {
  CHECK(IsReciprocalExact(
      {Vector(AluVectorOpcode::kCndGe, To(2, kXYZ), {kReciprocal, Register(0), Register(0)})}));
  CHECK_FALSE(IsReciprocalExact(
      {Vector(AluVectorOpcode::kCndGe, To(2, kXYZ), {Register(0), kReciprocal, Constant(0)})}));
}

REX_TEST_CASE("The coordinates of a texture fetch are exact", "[gpu]") {
  CHECK(IsReciprocalExact({Fetch(2, kReciprocal)}));
  CHECK_FALSE(IsReciprocalExact({Fetch(2, Register(0))}));
}

REX_TEST_CASE("Only the components that a decision reads are exact", "[gpu]") {
  // floor of r1.x, while the reciprocal is in r1.w.
  CHECK_FALSE(IsReciprocalExact(
      {Vector(AluVectorOpcode::kFloor, To(2, 0b0001), {Component(1, SwizzleSource::kX)})}));
}

REX_TEST_CASE("A value written over is not read, unless the write may not happen", "[gpu]") {
  const Instruction step = Vector(AluVectorOpcode::kFloor, To(2, 0b0001), {kReciprocal});
  const auto overwrite = [](bool is_conditional) {
    return Vector(AluVectorOpcode::kAdd, To(1, kW), {Register(0), Register(0)}, is_conditional);
  };
  CHECK_FALSE(IsReciprocalExact({overwrite(false), step}));
  CHECK(IsReciprocalExact({overwrite(true), step}));
  CHECK_FALSE(IsReciprocalExact({Fetch(1, Register(0)), step}));
}

REX_TEST_CASE("The previous scalar passes the need on", "[gpu]") {
  const Instruction product =
      Scalar(AluScalarOpcode::kMulsPrev, To(2, 0b0001), {Component(0, SwizzleSource::kY)});
  CHECK_FALSE(IsReciprocalExact({product}));
  CHECK(IsReciprocalExact({product, Vector(AluVectorOpcode::kFloor, To(3, 0b0001),
                                           {Component(2, SwizzleSource::kX)})}));
  // retain_prev stores it.
  ParsedALUInstruction retained;
  retained.scalar_opcode = AluScalarOpcode::kRetainPrev;
  retained.scalar_result = To(2, 0b0001);
  CHECK(IsReciprocalExact(
      {{retained, false},
       Vector(AluVectorOpcode::kFloor, To(3, 0b0001), {Component(2, SwizzleSource::kX)})}));
}

REX_TEST_CASE("Both operations of an instruction read before either stores", "[gpu]") {
  // floor r2.x, r1.w beside adds r1.w: the reciprocal is read before it is written over.
  ParsedALUInstruction instr;
  instr.vector_opcode = AluVectorOpcode::kFloor;
  instr.vector_and_constant_result = To(2, 0b0001);
  instr.vector_operands[instr.vector_operand_count++] = kReciprocal;
  instr.scalar_opcode = AluScalarOpcode::kAdds;
  instr.scalar_result = To(1, kW);
  instr.scalar_operands[instr.scalar_operand_count++] = Register(0);
  CHECK(IsReciprocalExact({{instr, false}}));
}

REX_TEST_CASE("A register read through aL may be any", "[gpu]") {
  InstructionOperand relative = Register(5);
  relative.storage_addressing_mode = InstructionStorageAddressingMode::kLoopRelative;
  CHECK(IsReciprocalExact({Vector(AluVectorOpcode::kFloor, To(2, kW), {relative})}));
}

REX_TEST_CASE("An instruction that was not looked at is exact", "[gpu]") {
  ExactResultFinder finder;
  CHECK(finder.IsScalarResultExact(0));
  finder.Find(std::vector<Instruction>{Reciprocal()});
  CHECK_FALSE(finder.IsScalarResultExact(0));
  CHECK(finder.IsScalarResultExact(1));
}
