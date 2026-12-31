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

void FiniteValueTracker::Reset() {
  last_id_ = 0;
  for (Vector& components : registers_) {
    for (Value& component : components) {
      component = NewValue(false);
    }
  }
  previous_scalar_ = NewValue(false);
}

bool FiniteValueTracker::AnyRegisterMayBeNonFinite() const {
  return std::ranges::any_of(registers_, [](const Vector& components) {
    return std::ranges::any_of(components, &Value::may_be_non_finite);
  });
}

FiniteValueTracker::Value FiniteValueTracker::GetValue(const InstructionOperand& operand,
                                                       u32 component_index) const {
  // An id of 0 matches no other value, not even another 0 (Multiply).
  const SwizzleSource component = operand.GetComponent(component_index);
  if (component > SwizzleSource::kW ||
      operand.storage_source != InstructionStorageSource::kRegister) {
    return Value{};
  }
  if (operand.storage_addressing_mode != InstructionStorageAddressingMode::kAbsolute ||
      operand.storage_index >= kRegisterCount) {
    return Value{0, AnyRegisterMayBeNonFinite()};
  }
  Value value = registers_[operand.storage_index][std::to_underlying(component)];
  if (operand.is_negated && value.kind == Kind::kSquaredLength) {
    // The square root of a negative value is NaN.
    value.kind = Kind::kOther;
  }
  return value;
}

FiniteValueTracker::Value FiniteValueTracker::Multiply(const Value& a, const Value& b) {
  for (const auto& [length, other] : {std::pair(&a, &b), std::pair(&b, &a)}) {
    if (length->kind != Kind::kInverseLength) {
      continue;
    }
    // No component is longer than its vector. Where the length is 0 so is the component, and the
    // multiplication itself, whose check stays, gives 0.
    const bool is_component = other->id && !other->may_be_non_finite &&
                              std::ranges::find(length->of, other->id) != length->of.end();
    const bool is_squared_length = other->kind == Kind::kSquaredLength && other->of == length->of;
    if (is_component || is_squared_length) {
      return NewValue(false);
    }
  }
  return NewValue(a.may_be_non_finite || b.may_be_non_finite);
}

FiniteValueTracker::Value FiniteValueTracker::ReciprocalSquareRoot(const Value& value) {
  Value result = NewValue(true);
  if (value.kind == Kind::kSquaredLength) {
    result.kind = Kind::kInverseLength;
    result.of = value.of;
  }
  return result;
}

FiniteValueTracker::Value FiniteValueTracker::DotProduct(const ParsedALUInstruction& instr,
                                                         u32 component_count) {
  const InstructionOperand& a = instr.vector_operands[0];
  const InstructionOperand& b = instr.vector_operands[1];
  Value result = NewValue(false);
  bool are_components_known = true;
  for (u32 i = 0; i < component_count; ++i) {
    const Value component = GetValue(a, i);
    result.may_be_non_finite |= component.may_be_non_finite || GetValue(b, i).may_be_non_finite;
    result.of[i] = component.id;
    are_components_known &= component.id != 0;
  }
  const u32 component_mask = (u32{1} << component_count) - 1;
  if (are_components_known && !result.may_be_non_finite &&
      (a.GetIdenticalComponents(b) & component_mask) == component_mask) {
    result.kind = Kind::kSquaredLength;
  } else {
    result.of = {};
  }
  return result;
}

FiniteValueTracker::Value FiniteValueTracker::VectorResult(const ParsedALUInstruction& instr,
                                                           u32 i) {
  const InstructionOperand* const operands = instr.vector_operands;
  auto may = [&](u32 operand_index, u32 component_index) {
    return GetValue(operands[operand_index], component_index).may_be_non_finite;
  };
  switch (instr.vector_opcode) {
    case AluVectorOpcode::kAdd:
      return NewValue(may(0, i) || may(1, i));
    case AluVectorOpcode::kMul:
      return Multiply(GetValue(operands[0], i), GetValue(operands[1], i));
    case AluVectorOpcode::kMad: {
      const Value product = Multiply(GetValue(operands[0], i), GetValue(operands[1], i));
      return NewValue(product.may_be_non_finite || may(2, i));
    }
    case AluVectorOpcode::kMax:
    case AluVectorOpcode::kMin:
    case AluVectorOpcode::kMaxA:
      if (operands[0].GetIdenticalComponents(operands[1]) & (u32{1} << i)) {
        return GetValue(operands[0], i);
      }
      return NewValue(may(0, i) || may(1, i));
    case AluVectorOpcode::kSeq:
    case AluVectorOpcode::kSgt:
    case AluVectorOpcode::kSge:
    case AluVectorOpcode::kSne:
    case AluVectorOpcode::kKillEq:
    case AluVectorOpcode::kKillGt:
    case AluVectorOpcode::kKillGe:
    case AluVectorOpcode::kKillNe:
      return NewValue(false);
    case AluVectorOpcode::kFrc:
    case AluVectorOpcode::kTrunc:
    case AluVectorOpcode::kFloor:
      return NewValue(may(0, i));
    case AluVectorOpcode::kCndEq:
    case AluVectorOpcode::kCndGe:
    case AluVectorOpcode::kCndGt:
      return NewValue(may(1, i) || may(2, i));
    case AluVectorOpcode::kDp4:
      return DotProduct(instr, 4);
    case AluVectorOpcode::kDp3:
      return DotProduct(instr, 3);
    case AluVectorOpcode::kDp2Add: {
      const Value product = DotProduct(instr, 2);
      return NewValue(product.may_be_non_finite || may(2, 0));
    }
    default: {
      // cube, max4, setp_push, dst: any component of any operand.
      bool may_be_non_finite = false;
      for (u32 j = 0; j < instr.vector_operand_count; ++j) {
        for (u32 k = 0; k < 4; ++k) {
          may_be_non_finite |= may(j, k);
        }
      }
      return NewValue(may_be_non_finite);
    }
  }
}

FiniteValueTracker::Value FiniteValueTracker::ScalarResult(const ParsedALUInstruction& instr) {
  const Value a = instr.scalar_operand_count ? GetValue(instr.scalar_operands[0], 0) : Value{};
  switch (instr.scalar_opcode) {
    case AluScalarOpcode::kAdds:
    case AluScalarOpcode::kSubs:
      return NewValue(a.may_be_non_finite || MayBeNonFinite(instr.scalar_operands[0], 1));
    case AluScalarOpcode::kAddsPrev:
    case AluScalarOpcode::kSubsPrev:
      return NewValue(a.may_be_non_finite || previous_scalar_.may_be_non_finite);
    case AluScalarOpcode::kMuls:
      return Multiply(a, GetValue(instr.scalar_operands[0], 1));
    case AluScalarOpcode::kMulsPrev:
      return Multiply(a, previous_scalar_);
    case AluScalarOpcode::kMaxs:
    case AluScalarOpcode::kMins:
    case AluScalarOpcode::kMaxAs:
    case AluScalarOpcode::kMaxAsf:
      if (instr.scalar_operands[0].GetComponent(0) == instr.scalar_operands[0].GetComponent(1)) {
        return a;
      }
      return NewValue(a.may_be_non_finite || MayBeNonFinite(instr.scalar_operands[0], 1));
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
      return NewValue(false);
    case AluScalarOpcode::kFrcs:
    case AluScalarOpcode::kTruncs:
    case AluScalarOpcode::kFloors:
    case AluScalarOpcode::kSin:
    case AluScalarOpcode::kCos:
    case AluScalarOpcode::kSetpInv:
    case AluScalarOpcode::kSetpPop:
    case AluScalarOpcode::kSetpRstr:
      return NewValue(a.may_be_non_finite);
    case AluScalarOpcode::kRsq:
    case AluScalarOpcode::kRsqc:
    case AluScalarOpcode::kRsqf:
      return ReciprocalSquareRoot(a);
    case AluScalarOpcode::kSqrt: {
      const InstructionOperand& operand = instr.scalar_operands[0];
      const bool is_positive =
          (operand.is_absolute_value && !operand.is_negated) || a.kind == Kind::kSquaredLength;
      return NewValue(a.may_be_non_finite || !is_positive);
    }
    case AluScalarOpcode::kMulsc0:
    case AluScalarOpcode::kMulsc1:
      return Multiply(a, GetValue(instr.scalar_operands[1], 0));
    case AluScalarOpcode::kAddsc0:
    case AluScalarOpcode::kAddsc1:
    case AluScalarOpcode::kSubsc0:
    case AluScalarOpcode::kSubsc1:
      return NewValue(a.may_be_non_finite || MayBeNonFinite(instr.scalar_operands[1], 0));
    case AluScalarOpcode::kRetainPrev:
      return previous_scalar_;
    default:
      // rcp, log, exp and their clamped forms, muls_prev2 and setp_clr, which give infinities, NaN
      // or +-FLT_MAX, one multiplication away from an infinity.
      return NewValue(true);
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
    Value value =
        component <= SwizzleSource::kW ? values[std::to_underlying(component)] : NewValue(false);
    if (result.is_clamped) {
      // Clamped to 0...1, NaN to 0.
      value = NewValue(false);
    }
    if (is_relative) {
      for (Vector& components : registers_) {
        components[i] = NewValue(components[i].may_be_non_finite || value.may_be_non_finite);
      }
      continue;
    }
    Value& stored = registers_[result.storage_index][i];
    stored = is_conditional ? NewValue(stored.may_be_non_finite || value.may_be_non_finite) : value;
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
    previous_scalar_ = is_conditional ? NewValue(previous_scalar_.may_be_non_finite ||
                                                 scalar_value.may_be_non_finite)
                                      : scalar_value;
  }
  Store(instr.vector_and_constant_result, vector_values, is_conditional);
  Store(instr.scalar_result, {scalar_value, scalar_value, scalar_value, scalar_value},
        is_conditional);
}

void FiniteValueTracker::Process(const ParsedTextureFetchInstruction& instr, bool is_conditional) {
  // The computed LOD is a logarithm.
  const bool may_be_non_finite = instr.opcode == FetchOpcode::kGetTextureComputedLOD;
  Vector values;
  for (Value& value : values) {
    value = NewValue(may_be_non_finite);
  }
  Store(instr.result, values, is_conditional);
}

void FiniteValueTracker::Process(const ParsedVertexFetchInstruction& instr, bool is_conditional) {
  // Memory holds any bits.
  Vector values;
  for (Value& value : values) {
    value = NewValue(true);
  }
  Store(instr.result, values, is_conditional);
}

}  // namespace rex::gpu
