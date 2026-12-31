/**
 * @file        gpu/xenos/pipeline/shader/finite_value_tracker.h
 * @brief       Which values of a shader may be infinite or NaN, so that the multiplications that
 *              cannot meet one need no check for a zero operand.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>

#include <rex/types.h>
#include "gpu/xenos/pipeline/shader/shader.h"

namespace rex::gpu {

/**
 * The Xenos gives 0 for 0 * x, whatever x is. IEEE multiplication differs only when x is infinite
 * or NaN, so a translator needs the check for a zero operand only where an operand may be one.
 *
 * Follows a shader's instructions in order and keeps, for each register component, whether it may
 * be non finite: roots and logarithms of what may be negative, reciprocals and exponentials of what
 * may be non finite, the clamped forms of those operations, and what is computed from them. A
 * saturated result is finite.
 *
 * The results of rcp, rsq, log and exp that can be infinite but never NaN count as finite: the
 * translator holds them to +-kHeldMaximum where they are computed (MayScalarResultBeNonFinite
 * false), one operation in place of a check in each multiplication that reads them. 0 times the
 * held value is 0 as on the Xenos; any other product is as good as infinite, and two of them still
 * fit in a float.
 *
 * Taken as finite without proof: the interpolators, the float constants, the texels, the vertex
 * data, and sums and products of finite values (no overflow). An infinity that comes from one of
 * those is not seen.
 *
 * Only for shaders without labels (no loop, jump or call), where the order of the instructions is
 * the order they run in.
 */
class REX_GPU_XENOS_API FiniteValueTracker {
 public:
  /** 2^63. */
  static constexpr f32 kHeldMaximum = 9223372036854775808.0f;

  /**
   * Forgets everything: all registers finite, as at the start of a shader.
   *
   * @param are_reciprocals_held Whether rcp is among what the translator holds. Not in a vertex
   *                             shader, where an infinite coordinate discards the primitive.
   */
  void Reset(bool are_reciprocals_held = true);

  /** Whether a component of an operand may be infinite or NaN. */
  bool MayBeNonFinite(const InstructionOperand& operand, u32 component_index) const {
    return GetValue(operand, component_index).may_be_non_finite;
  }
  /** Whether the previous scalar result (ps) may be infinite or NaN. */
  bool MayPreviousScalarBeNonFinite() const { return previous_scalar_.may_be_non_finite; }
  /**
   * Whether the scalar operation's result may be infinite or NaN, asked before Process. An
   * infinity that has to be held to kHeldMaximum is not counted.
   */
  bool MayScalarResultBeNonFinite(const ParsedALUInstruction& instr) const {
    return ScalarResult(instr).may_be_non_finite;
  }

  /**
   * Takes an instruction's results into account, after its operands were asked about.
   *
   * @param is_conditional True if the instruction may not run for every pixel (its own predicate
   *                       or its exec's condition): what its results replace may stay.
   */
  void Process(const ParsedALUInstruction& instr, bool is_conditional);
  void Process(const ParsedTextureFetchInstruction& instr, bool is_conditional);
  void Process(const ParsedVertexFetchInstruction& instr, bool is_conditional);

 private:
  static constexpr u32 kRegisterCount = 64;

  struct Value {
    bool may_be_non_finite = false;
    /** Zero of either sign, or positive (or NaN, where it may be non finite). */
    bool is_non_negative = false;
  };
  using Vector = std::array<Value, 4>;

  /** What is known of a value that is one of two. */
  static Value EitherOf(const Value& a, const Value& b) {
    return {a.may_be_non_finite || b.may_be_non_finite, a.is_non_negative && b.is_non_negative};
  }

  Value GetValue(const InstructionOperand& operand, u32 component_index) const;
  bool AnyRegisterMayBeNonFinite() const;

  Value VectorResult(const ParsedALUInstruction& instr, u32 component_index) const;
  Value DotProduct(const ParsedALUInstruction& instr, u32 component_count) const;
  Value ScalarResult(const ParsedALUInstruction& instr) const;

  void Store(const InstructionResult& result, const Vector& values, bool is_conditional);

  std::array<Vector, kRegisterCount> registers_{};
  Value previous_scalar_;
  bool are_reciprocals_held_ = true;
};

}  // namespace rex::gpu
