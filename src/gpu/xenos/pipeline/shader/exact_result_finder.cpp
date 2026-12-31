/**
 * @file        gpu/xenos/pipeline/shader/exact_result_finder.cpp
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "gpu/xenos/pipeline/shader/exact_result_finder.h"

#include <algorithm>
#include <utility>

namespace rex::gpu {

using namespace rex::xenos::ucode;

namespace {

constexpr u32 kAllComponents = 0b1111;

}  // namespace

void ExactResultFinder::Find(const Shader& shader) {
  std::vector<Instruction> instructions;
  const u32* const ucode_dwords = shader.GetUcodeData().data();
  VertexFetchInstruction previous_vfetch_full{};
  bool is_ended = false;
  for (u32 i = 0; i < shader.GetCFPairIndexBound() * 2 && !is_ended; ++i) {
    ControlFlowInstruction cf_pair[2];
    UnpackControlFlowInstructions(ucode_dwords + size_t{i / 2} * 3, cf_pair);
    const ControlFlowInstruction& cf = cf_pair[i % 2];
    ParsedExecInstruction exec;
    switch (cf.GetOpcode()) {
      case ControlFlowOpcode::kExec:
      case ControlFlowOpcode::kExecEnd:
        ParseControlFlowExec(cf.exec, i, exec);
        break;
      case ControlFlowOpcode::kCondExec:
      case ControlFlowOpcode::kCondExecEnd:
      case ControlFlowOpcode::kCondExecPredClean:
      case ControlFlowOpcode::kCondExecPredCleanEnd:
        ParseControlFlowCondExec(cf.cond_exec, i, exec);
        break;
      case ControlFlowOpcode::kCondExecPred:
      case ControlFlowOpcode::kCondExecPredEnd:
        ParseControlFlowCondExecPred(cf.cond_exec_pred, i, exec);
        break;
      default:
        continue;
    }
    const bool is_exec_conditional = exec.type != ParsedExecInstruction::Type::kUnconditional;
    // Nothing after it runs, so it must not hide what came before.
    is_ended = exec.is_end && !is_exec_conditional;
    u32 sequence = exec.sequence;
    for (u32 j = 0; j < exec.instruction_count; ++j, sequence >>= 2) {
      const u32* const op_dwords = ucode_dwords + size_t{exec.instruction_address + j} * 3;
      if (!(sequence & 0b01)) {
        ParsedALUInstruction instr;
        ParseAluInstruction(*reinterpret_cast<const AluInstruction*>(op_dwords), shader.GetType(),
                            instr);
        instructions.push_back({instr, is_exec_conditional || instr.is_predicated});
        continue;
      }
      const auto& op = *reinterpret_cast<const FetchInstruction*>(op_dwords);
      if (op.GetOpcode() == FetchOpcode::kVertexFetch) {
        ParsedVertexFetchInstruction instr;
        if (ParseVertexFetchInstruction(op.GetVertexFetch(), previous_vfetch_full, instr)) {
          previous_vfetch_full = op.GetVertexFetch();
        }
        instructions.push_back({instr, is_exec_conditional || instr.is_predicated});
      } else {
        ParsedTextureFetchInstruction instr;
        if (ParseTextureFetchInstruction(op.GetTextureFetch(), instr)) {
          instructions.push_back({instr, is_exec_conditional || instr.is_predicated});
        }
      }
    }
  }
  Find(instructions);
}

void ExactResultFinder::Find(std::span<const Instruction> instructions) {
  registers_ = {};
  is_previous_scalar_exact_ = false;
  is_scalar_exact_.clear();
  for (size_t i = instructions.size(); i-- > 0;) {
    const bool is_conditional = instructions[i].is_conditional;
    if (const auto* alu = std::get_if<ParsedALUInstruction>(&instructions[i].parsed)) {
      is_scalar_exact_.push_back(Process(*alu, is_conditional));
      continue;
    }
    std::visit(
        [&](const auto& instr) {
          if constexpr (!std::is_same_v<std::decay_t<decltype(instr)>, ParsedALUInstruction>) {
            TakeResult(instr.result, is_conditional);
            for (size_t j = 0; j < instr.operand_count; ++j) {
              NeedOperand(instr.operands[j], kAllComponents);
            }
          }
        },
        instructions[i].parsed);
  }
  std::ranges::reverse(is_scalar_exact_);
}

u32 ExactResultFinder::TakeResult(const InstructionResult& result, bool is_conditional) {
  const u32 write_mask = result.GetUsedWriteMask();
  u32 written_exact = 0;
  switch (result.storage_target) {
    case InstructionStorageTarget::kNone:
      return 0;
    case InstructionStorageTarget::kRegister:
      if (result.storage_addressing_mode != InstructionStorageAddressingMode::kAbsolute ||
          result.storage_index >= kRegisterCount) {
        for (const u8 components : registers_) {
          written_exact |= components;
        }
      } else {
        u8& components = registers_[result.storage_index];
        written_exact = components;
        if (!is_conditional) {
          components &= static_cast<u8>(~write_mask);
        }
      }
      break;
    case InstructionStorageTarget::kColor:
      // The alpha test and alpha to coverage compare the first color's alpha.
      written_exact = result.storage_index == 0 ? 0b1000 : 0;
      break;
    default:
      written_exact = kAllComponents;
      break;
  }
  written_exact &= write_mask;
  u32 result_components = 0;
  for (u32 i = 0; i < 4; ++i) {
    if ((written_exact & (u32{1} << i)) && result.components[i] <= SwizzleSource::kW) {
      result_components |= u32{1} << std::to_underlying(result.components[i]);
    }
  }
  return result_components;
}

void ExactResultFinder::NeedOperand(const InstructionOperand& operand, u32 components) {
  if (!components || operand.storage_source != InstructionStorageSource::kRegister) {
    return;
  }
  u8 storage_components = 0;
  for (u32 i = 0; i < 4; ++i) {
    if ((components & (u32{1} << i)) && operand.GetComponent(i) <= SwizzleSource::kW) {
      storage_components |= static_cast<u8>(u32{1} << std::to_underlying(operand.GetComponent(i)));
    }
  }
  if (operand.storage_addressing_mode != InstructionStorageAddressingMode::kAbsolute ||
      operand.storage_index >= kRegisterCount) {
    for (u8& register_components : registers_) {
      register_components |= storage_components;
    }
    return;
  }
  registers_[operand.storage_index] |= storage_components;
}

bool ExactResultFinder::Process(const ParsedALUInstruction& instr, bool is_conditional) {
  // Both operations read their operands before either stores its result: the stores first here.
  u32 scalar_components = TakeResult(instr.scalar_result, is_conditional);
  const u32 vector_components = TakeResult(instr.vector_and_constant_result, is_conditional);
  if (instr.scalar_opcode == AluScalarOpcode::kRetainPrev) {
    is_previous_scalar_exact_ |= scalar_components != 0;
    scalar_components = 0;
  } else {
    scalar_components |= is_previous_scalar_exact_ ? 1 : 0;
    is_previous_scalar_exact_ &= is_conditional;
  }
  const bool is_scalar_exact = scalar_components != 0;

  const InstructionOperand* const operands = instr.vector_operands;
  // What a component of the result needs of each operand, where it is that component alone.
  u32 operand_components[3] = {vector_components, vector_components, vector_components};
  switch (instr.vector_opcode) {
    case AluVectorOpcode::kAdd:
    case AluVectorOpcode::kMul:
    case AluVectorOpcode::kMax:
    case AluVectorOpcode::kMin:
    case AluVectorOpcode::kMad:
      break;
    case AluVectorOpcode::kCndEq:
    case AluVectorOpcode::kCndGe:
    case AluVectorOpcode::kCndGt:
      operand_components[0] = kAllComponents;
      break;
    case AluVectorOpcode::kDp4:
    case AluVectorOpcode::kDst:
    case AluVectorOpcode::kMax4:
      std::ranges::fill(operand_components, vector_components ? kAllComponents : 0);
      break;
    case AluVectorOpcode::kDp3:
      std::ranges::fill(operand_components, vector_components ? 0b0111 : 0);
      break;
    case AluVectorOpcode::kDp2Add:
      operand_components[0] = operand_components[1] = vector_components ? 0b0011 : 0;
      operand_components[2] = vector_components ? 0b0001 : 0;
      break;
    default:
      std::ranges::fill(operand_components, kAllComponents);
      break;
  }
  for (u32 i = 0; i < instr.vector_operand_count; ++i) {
    NeedOperand(operands[i], operand_components[i]);
  }

  bool is_scalar_operand_exact = is_scalar_exact;
  switch (instr.scalar_opcode) {
    case AluScalarOpcode::kAddsPrev:
    case AluScalarOpcode::kSubsPrev:
    case AluScalarOpcode::kMulsPrev:
      is_previous_scalar_exact_ |= is_scalar_exact;
      break;
    case AluScalarOpcode::kAdds:
    case AluScalarOpcode::kSubs:
    case AluScalarOpcode::kMuls:
    case AluScalarOpcode::kMaxs:
    case AluScalarOpcode::kMins:
    case AluScalarOpcode::kExp:
    case AluScalarOpcode::kLogc:
    case AluScalarOpcode::kLog:
    case AluScalarOpcode::kRcpc:
    case AluScalarOpcode::kRcpf:
    case AluScalarOpcode::kRcp:
    case AluScalarOpcode::kRsqc:
    case AluScalarOpcode::kRsqf:
    case AluScalarOpcode::kRsq:
    case AluScalarOpcode::kSqrt:
    case AluScalarOpcode::kMulsc0:
    case AluScalarOpcode::kMulsc1:
    case AluScalarOpcode::kAddsc0:
    case AluScalarOpcode::kAddsc1:
    case AluScalarOpcode::kSubsc0:
    case AluScalarOpcode::kSubsc1:
    case AluScalarOpcode::kSin:
    case AluScalarOpcode::kCos:
    case AluScalarOpcode::kRetainPrev:
      break;
    default:
      is_scalar_operand_exact = true;
      is_previous_scalar_exact_ |= instr.scalar_opcode == AluScalarOpcode::kMulsPrev2;
      break;
  }
  if (is_scalar_operand_exact) {
    for (u32 i = 0; i < instr.scalar_operand_count; ++i) {
      NeedOperand(instr.scalar_operands[i], kAllComponents);
    }
  }
  return is_scalar_exact;
}

}  // namespace rex::gpu
