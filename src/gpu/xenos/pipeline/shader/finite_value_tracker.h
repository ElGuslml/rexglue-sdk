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
 * be non finite: the results of rcp, rsq, log and exp, square roots of what may be negative, and
 * what is computed from them. A saturated result is finite, and so is a vector divided by its own
 * length (dp3, rsq, mul).
 *
 * Taken as finite without proof: the interpolators, the float constants, the texels, and sums and
 * products of finite values (no overflow). An infinity that comes from one of those is not seen.
 *
 * Only for shaders without labels (no loop, jump or call), where the order of the instructions is
 * the order they run in.
 */
class REX_GPU_XENOS_API FiniteValueTracker {
 public:
  /** Forgets everything: all registers finite, as at the start of a pixel shader. */
  void Reset();

  /** Whether a component of an operand may be infinite or NaN. */
  bool MayBeNonFinite(const InstructionOperand& operand, u32 component_index) const {
    return GetValue(operand, component_index).may_be_non_finite;
  }
  /** Whether the previous scalar result (ps) may be infinite or NaN. */
  bool MayPreviousScalarBeNonFinite() const { return previous_scalar_.may_be_non_finite; }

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

  enum class Kind : u8 {
    kOther,
    /** x * x + y * y + ... of the values in `of`. */
    kSquaredLength,
    /** The reciprocal square root of that. */
    kInverseLength,
  };

  struct Value {
    /** The same for two components with the same magnitude because one is a copy of the other. */
    u32 id = 0;
    bool may_be_non_finite = false;
    Kind kind = Kind::kOther;
    std::array<u32, 4> of{};
  };
  using Vector = std::array<Value, 4>;

  Value NewValue(bool may_be_non_finite) { return Value{++last_id_, may_be_non_finite}; }
  Value GetValue(const InstructionOperand& operand, u32 component_index) const;
  bool AnyRegisterMayBeNonFinite() const;

  /** The product of two values, with 0 * x = 0. */
  Value Multiply(const Value& a, const Value& b);
  Value ReciprocalSquareRoot(const Value& value);
  Value VectorResult(const ParsedALUInstruction& instr, u32 component_index);
  Value DotProduct(const ParsedALUInstruction& instr, u32 component_count);
  Value ScalarResult(const ParsedALUInstruction& instr);

  void Store(const InstructionResult& result, const Vector& values, bool is_conditional);

  std::array<Vector, kRegisterCount> registers_{};
  Value previous_scalar_;
  u32 last_id_ = 0;
};

}  // namespace rex::gpu
