/**
 * @file        gpu/xenos/pipeline/shader/exact_result_finder.h
 * @brief       Which results of a shader's roots, reciprocals, logarithms and exponentials have to
 *              be rounded as the Xenos rounds them.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <span>
#include <variant>
#include <vector>

#include <rex/types.h>
#include "gpu/xenos/pipeline/shader/shader.h"

namespace rex::gpu {

/**
 * The Xenos computes rcp, rsq, sqrt, log and exp to fewer bits than a host GPU, and games count on
 * it where a decision hangs on the last bits: a floor of what should be a whole number, a
 * comparison of two values that should be equal. Where the result only goes into a color through
 * sums, products and the like, the last bits are lost in the color's own rounding.
 *
 * Follows a shader's instructions from the last to the first, and keeps for each register component
 * whether a decision hangs on it: the operands of comparisons, of floor, trunc and frc, of cube,
 * kill and the predicate's operations, a0, the coordinates of a texture fetch, a register read
 * through aL, and the alpha of the first color, which the alpha test compares.
 *
 * Only for pixel shaders without labels (no loop, jump or call), where the order of the
 * instructions is the order they run in.
 */
class REX_GPU_XENOS_API ExactResultFinder {
 public:
  struct Instruction {
    std::variant<ParsedALUInstruction, ParsedTextureFetchInstruction, ParsedVertexFetchInstruction>
        parsed;
    /** The instruction may not run for every pixel: its own predicate or its exec's condition. */
    bool is_conditional = false;
  };

  /** Looks at a whole shader, in the order a translator goes through its instructions. */
  void Find(const Shader& shader);
  void Find(std::span<const Instruction> instructions);

  /**
   * Whether the scalar result of an ALU instruction has to be exact.
   *
   * @param alu_index Counts the ALU instructions given to Find. True past the last one.
   */
  bool IsScalarResultExact(size_t alu_index) const {
    return alu_index >= is_scalar_exact_.size() || is_scalar_exact_[alu_index];
  }

 private:
  static constexpr u32 kRegisterCount = 64;

  /** Which components (bits) of what the instruction stores have to be exact, before the store. */
  u32 TakeResult(const InstructionResult& result, bool is_conditional);
  void NeedOperand(const InstructionOperand& operand, u32 components);
  bool Process(const ParsedALUInstruction& instr, bool is_conditional);

  /** Bit i of a register: component i has to be exact. */
  std::array<u8, kRegisterCount> registers_{};
  bool is_previous_scalar_exact_ = false;
  std::vector<bool> is_scalar_exact_;
};

}  // namespace rex::gpu
