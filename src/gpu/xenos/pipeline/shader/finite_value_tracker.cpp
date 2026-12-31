/**
 * @file        gpu/xenos/pipeline/shader/finite_value_tracker.cpp
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "gpu/xenos/pipeline/shader/finite_value_tracker.h"

#include <algorithm>
#include <utility>

namespace rex::gpu {

using xenos::ucode::AluScalarOpcode;
using xenos::ucode::AluVectorOpcode;
using xenos::ucode::FetchOpcode;

void FiniteValueTracker::Reset(bool are_reciprocals_held) {
  are_reciprocals_held_ = are_reciprocals_held;
  registers_ = {};
  previous_scalar_ = {};
}

bool FiniteValueTracker::AnyRegisterMayBeNonFinite() const {
  return std::ranges::any_of(registers_, [](const Vector& components) {
    return std::ranges::any_of(components, &Value::may_be_non_finite);
  });
}

FiniteValueTracker::Value FiniteValueTracker::GetValue(const InstructionOperand& operand,
                                                       u32 component_index) const {
  Value value;
  const SwizzleSource component = operand.GetComponent(component_index);
  if (component > SwizzleSource::kW) {
    // 0 or 1.
    value.is_non_negative = true;
  } else if (operand.storage_source == InstructionStorageSource::kRegister) {
    if (operand.storage_addressing_mode != InstructionStorageAddressingMode::kAbsolute ||
        operand.storage_index >= kRegisterCount) {
      value.may_be_non_finite = AnyRegisterMayBeNonFinite();
    } else {
      value = registers_[operand.storage_index][std::to_underlying(component)];
    }
  }
  value.is_non_negative =
      !operand.is_negated && (operand.is_absolute_value || value.is_non_negative);
  return value;
}

FiniteValueTracker::Value FiniteValueTracker::DotProduct(const ParsedALUInstruction& instr,
                                                         u32 component_count) const {
  const u32 identical_components =
      instr.vector_operands[0].GetIdenticalComponents(instr.vector_operands[1]);
  Value result{false, true};
  for (u32 i = 0; i < component_count; ++i) {
    const Value a = GetValue(instr.vector_operands[0], i);
    const Value b = GetValue(instr.vector_operands[1], i);
    result.may_be_non_finite |= a.may_be_non_finite || b.may_be_non_finite;
    result.is_non_negative &=
        (identical_components & (u32{1} << i)) || (a.is_non_negative && b.is_non_negative);
  }
  return result;
}

FiniteValueTracker::Value FiniteValueTracker::VectorResult(const ParsedALUInstruction& instr,
                                                           u32 i) const {
  const InstructionOperand* const operands = instr.vector_operands;
  // Of the operands that the operation reads.
  const Value a = instr.vector_operand_count > 0 ? GetValue(operands[0], i) : Value{};
  const Value b = instr.vector_operand_count > 1 ? GetValue(operands[1], i) : Value{};
  const bool are_identical = instr.vector_operand_count > 1 &&
                             (operands[0].GetIdenticalComponents(operands[1]) & (u32{1} << i));
  const Value sum{a.may_be_non_finite || b.may_be_non_finite,
                  a.is_non_negative && b.is_non_negative};
  const Value product{sum.may_be_non_finite, are_identical || sum.is_non_negative};
  switch (instr.vector_opcode) {
    case AluVectorOpcode::kAdd:
    case AluVectorOpcode::kMin:
      return sum;
    case AluVectorOpcode::kMul:
      return product;
    case AluVectorOpcode::kMad: {
      const Value addend = GetValue(operands[2], i);
      return {product.may_be_non_finite || addend.may_be_non_finite,
              product.is_non_negative && addend.is_non_negative};
    }
    case AluVectorOpcode::kMax:
    case AluVectorOpcode::kMaxA:
      return {sum.may_be_non_finite, a.is_non_negative || b.is_non_negative};
    case AluVectorOpcode::kSeq:
    case AluVectorOpcode::kSgt:
    case AluVectorOpcode::kSge:
    case AluVectorOpcode::kSne:
    case AluVectorOpcode::kKillEq:
    case AluVectorOpcode::kKillGt:
    case AluVectorOpcode::kKillGe:
    case AluVectorOpcode::kKillNe:
      return {false, true};
    case AluVectorOpcode::kFrc:
      return {a.may_be_non_finite, true};
    case AluVectorOpcode::kTrunc:
    case AluVectorOpcode::kFloor:
      return a;
    case AluVectorOpcode::kCndEq:
    case AluVectorOpcode::kCndGe:
    case AluVectorOpcode::kCndGt: {
      const Value c = GetValue(operands[2], i);
      return {b.may_be_non_finite || c.may_be_non_finite, b.is_non_negative && c.is_non_negative};
    }
    case AluVectorOpcode::kDp4:
      return DotProduct(instr, 4);
    case AluVectorOpcode::kDp3:
      return DotProduct(instr, 3);
    case AluVectorOpcode::kDp2Add: {
      const Value dot_product = DotProduct(instr, 2);
      const Value addend = GetValue(operands[2], 0);
      return {dot_product.may_be_non_finite || addend.may_be_non_finite,
              dot_product.is_non_negative && addend.is_non_negative};
    }
    default: {
      // cube, max4, setp_push, dst: any component of any operand.
      Value result;
      for (u32 j = 0; j < instr.vector_operand_count; ++j) {
        for (u32 k = 0; k < 4; ++k) {
          result.may_be_non_finite |= MayBeNonFinite(operands[j], k);
        }
      }
      return result;
    }
  }
}

FiniteValueTracker::Value FiniteValueTracker::ScalarResult(
    const ParsedALUInstruction& instr) const {
  const InstructionOperand* const operands = instr.scalar_operands;
  const Value a = instr.scalar_operand_count ? GetValue(operands[0], 0) : Value{};
  const auto sum = [&a](const Value& b) {
    return Value{a.may_be_non_finite || b.may_be_non_finite,
                 a.is_non_negative && b.is_non_negative};
  };
  const auto product = [&sum](const Value& b, bool are_identical) {
    Value result = sum(b);
    result.is_non_negative |= are_identical;
    return result;
  };
  switch (instr.scalar_opcode) {
    case AluScalarOpcode::kAdds:
    case AluScalarOpcode::kMins:
      return sum(GetValue(operands[0], 1));
    case AluScalarOpcode::kSubs:
      return {sum(GetValue(operands[0], 1)).may_be_non_finite, false};
    case AluScalarOpcode::kAddsPrev:
      return sum(previous_scalar_);
    case AluScalarOpcode::kSubsPrev:
      return {sum(previous_scalar_).may_be_non_finite, false};
    case AluScalarOpcode::kMuls:
      return product(GetValue(operands[0], 1),
                     operands[0].GetComponent(0) == operands[0].GetComponent(1));
    case AluScalarOpcode::kMulsPrev:
      return product(previous_scalar_, false);
    case AluScalarOpcode::kMulsc0:
    case AluScalarOpcode::kMulsc1:
      return product(GetValue(operands[1], 0),
                     operands[0].GetIdenticalComponents(operands[1]) & 0b0001);
    case AluScalarOpcode::kMaxs:
    case AluScalarOpcode::kMaxAs:
    case AluScalarOpcode::kMaxAsf: {
      const Value b = GetValue(operands[0], 1);
      return {a.may_be_non_finite || b.may_be_non_finite, a.is_non_negative || b.is_non_negative};
    }
    case AluScalarOpcode::kSeqs:
    case AluScalarOpcode::kSgts:
    case AluScalarOpcode::kSges:
    case AluScalarOpcode::kSnes:
    case AluScalarOpcode::kSetpEq:
    case AluScalarOpcode::kSetpNe:
    case AluScalarOpcode::kSetpGt:
    case AluScalarOpcode::kSetpGe:
    case AluScalarOpcode::kKillsEq:
    case AluScalarOpcode::kKillsGt:
    case AluScalarOpcode::kKillsGe:
    case AluScalarOpcode::kKillsNe:
    case AluScalarOpcode::kKillsOne:
      return {false, true};
    case AluScalarOpcode::kFrcs:
      return {a.may_be_non_finite, true};
    case AluScalarOpcode::kTruncs:
    case AluScalarOpcode::kFloors:
      return a;
    case AluScalarOpcode::kSin:
    case AluScalarOpcode::kCos:
    case AluScalarOpcode::kSetpInv:
    case AluScalarOpcode::kSetpPop:
    case AluScalarOpcode::kSetpRstr:
      return {a.may_be_non_finite, false};
    // The reciprocal and the exponential of a finite value are never NaN, and roots and logarithms
    // only of a negative one: what is left is infinity, which the translator holds.
    case AluScalarOpcode::kRcp:
      return {a.may_be_non_finite || !are_reciprocals_held_, a.is_non_negative};
    case AluScalarOpcode::kExp:
      return {a.may_be_non_finite, true};
    case AluScalarOpcode::kRsq:
    case AluScalarOpcode::kSqrt:
      return {a.may_be_non_finite || !a.is_non_negative, true};
    case AluScalarOpcode::kLog:
      return {a.may_be_non_finite || !a.is_non_negative, false};
    case AluScalarOpcode::kAddsc0:
    case AluScalarOpcode::kAddsc1:
      return sum(GetValue(operands[1], 0));
    case AluScalarOpcode::kSubsc0:
    case AluScalarOpcode::kSubsc1:
      return {sum(GetValue(operands[1], 0)).may_be_non_finite, false};
    case AluScalarOpcode::kRetainPrev:
      return previous_scalar_;
    default:
      // The clamped forms of rcp, rsq and log, muls_prev2 and setp_clr, which give NaN or
      // +-FLT_MAX, one multiplication away from an infinity.
      return {true, false};
  }
}

void FiniteValueTracker::Store(const InstructionResult& result, const Vector& values,
                               bool is_conditional) {
  if (result.storage_target != InstructionStorageTarget::kRegister) {
    return;
  }
  const bool is_relative =
      result.storage_addressing_mode != InstructionStorageAddressingMode::kAbsolute ||
      result.storage_index >= kRegisterCount;
  const u32 write_mask = result.GetUsedWriteMask();
  for (u32 i = 0; i < 4; ++i) {
    if (!(write_mask & (u32{1} << i))) {
      continue;
    }
    const SwizzleSource component = result.components[i];
    // The constants 0 and 1, or clamped to 0...1, NaN to 0.
    const Value value = component <= SwizzleSource::kW && !result.is_clamped
                            ? values[std::to_underlying(component)]
                            : Value{false, true};
    if (is_relative) {
      for (Vector& components : registers_) {
        components[i] = EitherOf(components[i], value);
      }
      continue;
    }
    Value& stored = registers_[result.storage_index][i];
    stored = is_conditional ? EitherOf(stored, value) : value;
  }
}

void FiniteValueTracker::Process(const ParsedALUInstruction& instr, bool is_conditional) {
  // Both operations read their operands before either stores its result.
  Vector vector_values;
  const u32 used_components = instr.vector_and_constant_result.GetUsedResultComponents();
  for (u32 i = 0; i < 4; ++i) {
    if (used_components & (u32{1} << i)) {
      vector_values[i] = VectorResult(instr, i);
    }
  }
  const Value scalar_value = ScalarResult(instr);
  if (instr.scalar_opcode != AluScalarOpcode::kRetainPrev) {
    previous_scalar_ = is_conditional ? EitherOf(previous_scalar_, scalar_value) : scalar_value;
  }
  Store(instr.vector_and_constant_result, vector_values, is_conditional);
  Store(instr.scalar_result, {scalar_value, scalar_value, scalar_value, scalar_value},
        is_conditional);
}

void FiniteValueTracker::Process(const ParsedTextureFetchInstruction& instr, bool is_conditional) {
  // The computed LOD is a logarithm.
  const bool may_be_non_finite = instr.opcode == FetchOpcode::kGetTextureComputedLOD;
  Vector values;
  values.fill({may_be_non_finite, false});
  Store(instr.result, values, is_conditional);
}

void FiniteValueTracker::Process(const ParsedVertexFetchInstruction& instr, bool is_conditional) {
  Vector values;
  values.fill({false, false});
  Store(instr.result, values, is_conditional);
}

}  // namespace rex::gpu
