/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <algorithm>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <rex/bit.h>
#include <rex/assert.h>
#include <rex/platform/perf.h>
#include <rex/xenos/ucode.h>
#include <rex/xenos/register.h>
#include "gpu/xenos/draw_extent_estimator.h"
#include "gpu/xenos/draw_state.h"
#include "gpu/xenos/physical_memory.h"
#include <rex/xenos/fetch.h>
#include <rex/xenos/format.h>
#include <rex/xenos/state.h>
#include <rex/memory.h>
#include "gpu/xenos/host/fixed_point.h"

namespace rex::gpu {

void DrawExtentEstimator::PositionYExportSink::Export(xenos::ucode::ExportRegister export_register,
                                                      const f32* value, u32 value_mask) {
  if (export_register == xenos::ucode::ExportRegister::kVSPosition) {
    if (value_mask & 0b0010) {
      position_y_ = value[1];
    }
    if (value_mask & 0b1000) {
      position_w_ = value[3];
    }
  } else if (export_register == xenos::ucode::ExportRegister::kVSPointSizeEdgeFlagKillVertex) {
    if (value_mask & 0b0001) {
      point_size_ = value[0];
    }
    if (value_mask & 0b0100) {
      vertex_kill_ = std::bit_cast<u32>(value[2]);
    }
  }
}

u32 DrawExtentEstimator::EstimateVertexMaxY(const Shader& vertex_shader) {
  REX_PROFILE_SCOPE("gpu");

  const xenos::RegisterFile& regs = register_file_;

  auto vgt_draw_initiator = regs.Get<xenos::reg::VGT_DRAW_INITIATOR>();
  if (!vgt_draw_initiator.num_indices) {
    return 0;
  }
  if (vgt_draw_initiator.source_select != xenos::SourceSelect::kDMA &&
      vgt_draw_initiator.source_select != xenos::SourceSelect::kAutoIndex) {
    return xenos::kTexture2DCubeMaxWidthHeight;
  }

  if (xenos::IsMajorModeExplicit(vgt_draw_initiator.major_mode, vgt_draw_initiator.prim_type) &&
      regs.Get<xenos::reg::VGT_OUTPUT_PATH_CNTL>().path_select ==
          xenos::VGTOutputPath::kTessellationEnable) {
    return xenos::kTexture2DCubeMaxWidthHeight;
  }

  REX_ASSERT(vertex_shader.GetType() == xenos::ShaderType::kVertex);
  REX_ASSERT(vertex_shader.IsUcodeAnalyzed());
  if (!ShaderInterpreter::CanInterpretShader(vertex_shader)) {
    return xenos::kTexture2DCubeMaxWidthHeight;
  }

  auto vgt_dma_size = regs.Get<xenos::reg::VGT_DMA_SIZE>();
  union {
    const void* index_buffer;
    const u16* index_buffer_16;
    const u32* index_buffer_32;
  };
  xenos::Endian index_endian = vgt_dma_size.swap_mode;
  if (vgt_draw_initiator.source_select == xenos::SourceSelect::kDMA) {
    xenos::IndexFormat index_format = vgt_draw_initiator.index_size;
    u32 index_buffer_base = regs[std::to_underlying(xenos::Register::VGT_DMA_BASE)];
    if (index_format == xenos::IndexFormat::kInt16) {
      // Index endianness is handled as in the PrimitiveProcessor.
      if (index_endian == xenos::Endian::k8in32) {
        index_endian = xenos::Endian::k8in16;
      } else if (index_endian == xenos::Endian::k16in32) {
        index_endian = xenos::Endian::kNone;
      }
      index_buffer_base &= ~static_cast<u32>(sizeof(u16) - 1);
    } else {
      REX_ASSERT(index_format == xenos::IndexFormat::kInt32);
      index_buffer_base &= ~static_cast<u32>(sizeof(u32) - 1);
    }
    index_buffer = GetPhysicalToEndForRead(physical_memory_, index_buffer_base);
    if (!index_buffer) {
      return xenos::kTexture2DCubeMaxWidthHeight;
    }
  }
  auto pa_su_sc_mode_cntl = regs.Get<xenos::reg::PA_SU_SC_MODE_CNTL>();
  u32 reset_index = regs.Get<xenos::reg::VGT_MULTI_PRIM_IB_RESET_INDX>().reset_indx;
  u32 index_offset = regs.Get<xenos::reg::VGT_INDX_OFFSET>().indx_offset;
  u32 min_index = regs.Get<xenos::reg::VGT_MIN_VTX_INDX>().min_indx;
  u32 max_index = regs.Get<xenos::reg::VGT_MAX_VTX_INDX>().max_indx;

  auto pa_cl_vte_cntl = regs.Get<xenos::reg::PA_CL_VTE_CNTL>();
  f32 viewport_y_scale =
      pa_cl_vte_cntl.vport_y_scale_ena ? regs.Get<f32>(xenos::Register::PA_CL_VPORT_YSCALE) : 1.0f;
  f32 viewport_y_offset = pa_cl_vte_cntl.vport_y_offset_ena
                              ? regs.Get<f32>(xenos::Register::PA_CL_VPORT_YOFFSET)
                              : 0.0f;

  i32 point_vertex_min_diameter_float = 0;
  i32 point_vertex_max_diameter_float = 0;
  f32 point_constant_radius_y = 0.0f;
  if (vgt_draw_initiator.prim_type == xenos::PrimitiveType::kPointList) {
    auto pa_su_point_minmax = regs.Get<xenos::reg::PA_SU_POINT_MINMAX>();
    point_vertex_min_diameter_float =
        std::bit_cast<i32>(static_cast<f32>(pa_su_point_minmax.min_size) * (2.0f / 16.0f));
    point_vertex_max_diameter_float =
        std::bit_cast<i32>(static_cast<f32>(pa_su_point_minmax.max_size) * (2.0f / 16.0f));
    point_constant_radius_y =
        static_cast<f32>(regs.Get<xenos::reg::PA_SU_POINT_SIZE>().height) * (1.0f / 16.0f);
  }

  f32 max_y = -FLT_MAX;

  shader_interpreter_.SetShader(vertex_shader);

  PositionYExportSink position_y_export_sink;
  shader_interpreter_.SetExportSink(&position_y_export_sink);
  for (u32 i = 0; i < vgt_draw_initiator.num_indices; ++i) {
    u32 vertex_index;
    if (vgt_draw_initiator.source_select == xenos::SourceSelect::kDMA) {
      if (i < vgt_dma_size.num_words) {
        if (vgt_draw_initiator.index_size == xenos::IndexFormat::kInt16) {
          vertex_index = index_buffer_16[i];
        } else {
          vertex_index = index_buffer_32[i];
        }
        // The Xenos uses 24 bits of the index, as reset_indx is 24 bit.
        vertex_index = xenos::GPUSwap(vertex_index, index_endian) & 0xFFFFFF;
      } else {
        vertex_index = 0;
      }
      if (pa_su_sc_mode_cntl.multi_prim_ib_ena && vertex_index == reset_index) {
        continue;
      }
    } else {
      REX_ASSERT(vgt_draw_initiator.source_select == xenos::SourceSelect::kAutoIndex);
      vertex_index = i;
    }
    vertex_index =
        std::min(max_index, std::max(min_index, (vertex_index + index_offset) & 0xFFFFFF));

    position_y_export_sink.Reset();

    shader_interpreter_.GetTempRegisters()[0] = static_cast<f32>(vertex_index);
    shader_interpreter_.Execute();

    if (position_y_export_sink.GetVertexKill().has_value() &&
        (position_y_export_sink.GetVertexKill().value() & ~(UINT32_C(1) << 31))) {
      continue;
    }
    if (!position_y_export_sink.GetPositionY().has_value()) {
      continue;
    }
    f32 vertex_y = position_y_export_sink.GetPositionY().value();
    if (!pa_cl_vte_cntl.vtx_xy_fmt) {
      if (!position_y_export_sink.GetPositionW().has_value()) {
        continue;
      }
      vertex_y /= position_y_export_sink.GetPositionW().value();
    }

    vertex_y = vertex_y * viewport_y_scale + viewport_y_offset;

    if (vgt_draw_initiator.prim_type == xenos::PrimitiveType::kPointList) {
      f32 point_radius_y;
      if (position_y_export_sink.GetPointSize().has_value()) {
        point_radius_y =
            0.5f *
            std::bit_cast<f32>(std::min(
                point_vertex_max_diameter_float,
                std::max(point_vertex_min_diameter_float,
                         std::bit_cast<i32>(position_y_export_sink.GetPointSize().value()))));
      } else {
        point_radius_y = point_constant_radius_y;
      }
      vertex_y += point_radius_y;
    }

    max_y = std::max(max_y, vertex_y);
  }
  shader_interpreter_.SetExportSink(nullptr);

  i32 max_y_24p8 = gpu::FloatToD3D11Fixed16p8(max_y);
  if (regs.Get<xenos::reg::PA_SU_VTX_CNTL>().pix_center == xenos::PixelCenter::kD3DZero) {
    max_y_24p8 += 128;
  }
  if (pa_su_sc_mode_cntl.vtx_window_offset_enable) {
    max_y_24p8 += regs.Get<xenos::reg::PA_SC_WINDOW_OFFSET>().window_y_offset * 256;
  }
  // Top left rule, so the 0.5 sample is exclusive without MSAA and the 1.0 sample with MSAA.
  auto rb_surface_info = regs.Get<xenos::reg::RB_SURFACE_INFO>();
  return (static_cast<u32>(std::max(static_cast<i32>(0), max_y_24p8)) +
          ((rb_surface_info.msaa_samples == xenos::MSAASamples::k1X) ? 127 : 255)) >>
         8;
}

u32 DrawExtentEstimator::EstimateMaxY(bool try_to_estimate_vertex_max_y,
                                      const Shader& vertex_shader) {
  REX_PROFILE_SCOPE("gpu");

  const xenos::RegisterFile& regs = register_file_;

  auto pa_sc_window_offset = regs.Get<xenos::reg::PA_SC_WINDOW_OFFSET>();
  i32 window_y_offset = pa_sc_window_offset.window_y_offset;

  auto pa_sc_window_scissor_br = regs.Get<xenos::reg::PA_SC_WINDOW_SCISSOR_BR>();
  i32 scissor_bottom = static_cast<i32>(pa_sc_window_scissor_br.br_y);
  bool scissor_window_offset =
      !regs.Get<xenos::reg::PA_SC_WINDOW_SCISSOR_TL>().window_offset_disable;
  if (scissor_window_offset) {
    scissor_bottom += window_y_offset;
  }
  auto pa_sc_screen_scissor_br = regs.Get<xenos::reg::PA_SC_SCREEN_SCISSOR_BR>();
  scissor_bottom = std::min(scissor_bottom, static_cast<i32>(pa_sc_screen_scissor_br.br_y));
  u32 max_y = static_cast<u32>(std::max(scissor_bottom, static_cast<i32>(0)));

  if (regs.Get<xenos::reg::PA_CL_CLIP_CNTL>().clip_disable) {
    if (try_to_estimate_vertex_max_y && settings_.execute_unclipped_draw_vs_on_cpu.Get()) {
      bool estimate_vertex_max_y;
      if (settings_.execute_unclipped_draw_vs_on_cpu_with_scissor.Get()) {
        estimate_vertex_max_y = true;
      } else {
        estimate_vertex_max_y = false;
        if (scissor_bottom >= static_cast<i32>(xenos::kTexture2DCubeMaxWidthHeight)) {
          i32 scissor_right = static_cast<i32>(pa_sc_window_scissor_br.br_x);
          if (scissor_window_offset) {
            scissor_right += pa_sc_window_offset.window_x_offset;
          }
          scissor_right = std::min(scissor_right, static_cast<i32>(pa_sc_screen_scissor_br.br_x));
          if (scissor_right >= static_cast<i32>(xenos::kTexture2DCubeMaxWidthHeight)) {
            estimate_vertex_max_y = true;
          }
        }
      }
      if (estimate_vertex_max_y) {
        max_y = std::min(max_y, EstimateVertexMaxY(vertex_shader));
      }
    }
  } else {
    auto pa_cl_vte_cntl = regs.Get<xenos::reg::PA_CL_VTE_CNTL>();
    f32 viewport_bottom = 0.0f;
    if (regs.Get<xenos::reg::PA_SU_SC_MODE_CNTL>().vtx_window_offset_enable) {
      viewport_bottom += static_cast<f32>(window_y_offset);
    }
    if (regs.Get<xenos::reg::PA_SU_VTX_CNTL>().pix_center == xenos::PixelCenter::kD3DZero) {
      viewport_bottom += 0.5f;
    }
    if (pa_cl_vte_cntl.vport_y_offset_ena) {
      viewport_bottom += regs.Get<f32>(xenos::Register::PA_CL_VPORT_YOFFSET);
    }
    viewport_bottom += pa_cl_vte_cntl.vport_y_scale_ena
                           ? std::abs(regs.Get<f32>(xenos::Register::PA_CL_VPORT_YSCALE))
                           : 1.0f;
    max_y = static_cast<u32>(std::min(static_cast<f32>(max_y), std::max(0.0f, viewport_bottom)));
  }

  return max_y;
}

void DrawExtentEstimator::PositionExportSink::Export(xenos::ucode::ExportRegister export_register,
                                                     const f32* value, u32 value_mask) {
  if (export_register == xenos::ucode::ExportRegister::kVSPosition) {
    for (u32 i = 0; i < 4; ++i) {
      if (value_mask & (static_cast<u32>(1) << i)) {
        position_[i] = value[i];
        position_mask_ |= static_cast<u32>(1) << i;
      }
    }
  } else if (export_register == xenos::ucode::ExportRegister::kVSPointSizeEdgeFlagKillVertex) {
    if (value_mask & 0b0100) {
      vertex_kill_ = std::bit_cast<u32>(value[2]);
    }
  }
}

u32 DrawExtentEstimator::GetFullCoverageHeight(const Shader& vertex_shader, u32 width,
                                               u32 max_height) {
  REX_PROFILE_SCOPE("gpu");

  const xenos::RegisterFile& regs = register_file_;

  if (!width || !max_height) {
    return 0;
  }

  // One triangle, rectangle or quad, with indices from memory or generated.
  auto vgt_draw_initiator = regs.Get<xenos::reg::VGT_DRAW_INITIATOR>();
  u32 vertex_count = vgt_draw_initiator.num_indices;
  xenos::PrimitiveType prim_type = vgt_draw_initiator.prim_type;
  bool is_rectangle = false;
  if (vertex_count == 3) {
    is_rectangle = prim_type == xenos::PrimitiveType::kRectangleList;
    if (!is_rectangle && prim_type != xenos::PrimitiveType::kTriangleList &&
        prim_type != xenos::PrimitiveType::kTriangleStrip &&
        prim_type != xenos::PrimitiveType::kTriangleFan) {
      return 0;
    }
  } else if (vertex_count == 4) {
    if (prim_type != xenos::PrimitiveType::kTriangleStrip &&
        prim_type != xenos::PrimitiveType::kTriangleFan &&
        prim_type != xenos::PrimitiveType::kQuadList) {
      return 0;
    }
  } else {
    return 0;
  }
  if (vgt_draw_initiator.source_select != xenos::SourceSelect::kDMA &&
      vgt_draw_initiator.source_select != xenos::SourceSelect::kAutoIndex) {
    return 0;
  }
  if (xenos::IsMajorModeExplicit(vgt_draw_initiator.major_mode, prim_type) &&
      regs.Get<xenos::reg::VGT_OUTPUT_PATH_CNTL>().path_select ==
          xenos::VGTOutputPath::kTessellationEnable) {
    return 0;
  }
  REX_ASSERT(vertex_shader.GetType() == xenos::ShaderType::kVertex);
  REX_ASSERT(vertex_shader.IsUcodeAnalyzed());
  if (!ShaderInterpreter::CanInterpretShader(vertex_shader)) {
    return 0;
  }

  // The scissor limits the height, and must contain the width (not clamped to the surface pitch:
  // the width may be the EDRAM tile-aligned one, slightly larger than the pitch).
  draw_state::Scissor scissor;
  draw_state::GetScissor(regs, scissor, false);
  if (scissor.offset[0] || scissor.offset[1] || scissor.extent[0] < width) {
    return 0;
  }
  max_height = std::min(max_height, scissor.extent[1]);
  if (!max_height) {
    return 0;
  }

  // Culling and polygon mode can leave the primitive undrawn or drawn as lines or points.
  auto pa_su_sc_mode_cntl = regs.Get<xenos::reg::PA_SU_SC_MODE_CNTL>();
  if (!is_rectangle) {
    if (pa_su_sc_mode_cntl.cull_front || pa_su_sc_mode_cntl.cull_back) {
      return 0;
    }
    if (pa_su_sc_mode_cntl.poly_mode == xenos::PolygonModeEnable::kDualMode &&
        (pa_su_sc_mode_cntl.polymode_front_ptype != xenos::PolygonType::kTriangles ||
         pa_su_sc_mode_cntl.polymode_back_ptype != xenos::PolygonType::kTriangles)) {
      return 0;
    }
  }

  // With clipping, only what's inside the viewport and the depth range is drawn: the viewport must
  // contain the rectangle and each vertex's depth is checked; no user clip planes.
  auto pa_cl_clip_cntl = regs.Get<xenos::reg::PA_CL_CLIP_CNTL>();
  bool clipping = !pa_cl_clip_cntl.clip_disable;
  if (pa_cl_clip_cntl.value & 0b111111) {
    return 0;
  }
  auto pa_cl_vte_cntl = regs.Get<xenos::reg::PA_CL_VTE_CNTL>();
  f32 viewport_x_scale =
      pa_cl_vte_cntl.vport_x_scale_ena ? regs.Get<f32>(xenos::Register::PA_CL_VPORT_XSCALE) : 1.0f;
  f32 viewport_x_offset = pa_cl_vte_cntl.vport_x_offset_ena
                              ? regs.Get<f32>(xenos::Register::PA_CL_VPORT_XOFFSET)
                              : 0.0f;
  f32 viewport_y_scale =
      pa_cl_vte_cntl.vport_y_scale_ena ? regs.Get<f32>(xenos::Register::PA_CL_VPORT_YSCALE) : 1.0f;
  f32 viewport_y_offset = pa_cl_vte_cntl.vport_y_offset_ena
                              ? regs.Get<f32>(xenos::Register::PA_CL_VPORT_YOFFSET)
                              : 0.0f;
  if (clipping) {
    if (pa_cl_vte_cntl.vtx_xy_fmt) {
      return 0;
    }
    // Normalized device coordinates -1...1 must map to at least 0...width, and the viewport limits
    // the height.
    if (!(viewport_x_offset - std::fabs(viewport_x_scale) <= 0.0f &&
          viewport_x_offset + std::fabs(viewport_x_scale) >= static_cast<f32>(width) &&
          viewport_y_offset - std::fabs(viewport_y_scale) <= 0.0f)) {
      return 0;
    }
    f32 viewport_bottom = viewport_y_offset + std::fabs(viewport_y_scale);
    if (!(viewport_bottom >= 1.0f)) {
      return 0;
    }
    max_height = std::min(max_height, static_cast<u32>(std::min(viewport_bottom, 65536.0f)));
  }
  f32 vertex_x_offset = 0.0f, vertex_y_offset = 0.0f;
  if (pa_su_sc_mode_cntl.vtx_window_offset_enable) {
    auto pa_sc_window_offset = regs.Get<xenos::reg::PA_SC_WINDOW_OFFSET>();
    vertex_x_offset += static_cast<f32>(pa_sc_window_offset.window_x_offset);
    vertex_y_offset += static_cast<f32>(pa_sc_window_offset.window_y_offset);
  }
  if (regs.Get<xenos::reg::PA_SU_VTX_CNTL>().pix_center == xenos::PixelCenter::kD3DZero) {
    // Pixel centers at integer coordinates: the same as vertices shifted by half a pixel with
    // centers at .5 (see EstimateVertexMaxY).
    vertex_x_offset += 0.5f;
    vertex_y_offset += 0.5f;
  }

  // The indices, fetched as the primitive processor and EstimateVertexMaxY do.
  union {
    const void* index_buffer;
    const u16* index_buffer_16;
    const u32* index_buffer_32;
  };
  index_buffer = nullptr;
  auto vgt_dma_size = regs.Get<xenos::reg::VGT_DMA_SIZE>();
  xenos::Endian index_endian = vgt_dma_size.swap_mode;
  if (vgt_draw_initiator.source_select == xenos::SourceSelect::kDMA) {
    u32 index_buffer_base = regs[std::to_underlying(xenos::Register::VGT_DMA_BASE)];
    if (vgt_draw_initiator.index_size == xenos::IndexFormat::kInt16) {
      if (index_endian == xenos::Endian::k8in32) {
        index_endian = xenos::Endian::k8in16;
      } else if (index_endian == xenos::Endian::k16in32) {
        index_endian = xenos::Endian::kNone;
      }
      index_buffer_base &= ~static_cast<u32>(sizeof(u16) - 1);
    } else {
      REX_ASSERT(vgt_draw_initiator.index_size == xenos::IndexFormat::kInt32);
      index_buffer_base &= ~static_cast<u32>(sizeof(u32) - 1);
    }
    index_buffer = GetPhysicalToEndForRead(physical_memory_, index_buffer_base);
    if (!index_buffer) {
      return 0;
    }
  }
  u32 reset_index = regs.Get<xenos::reg::VGT_MULTI_PRIM_IB_RESET_INDX>().reset_indx;
  u32 index_offset = regs.Get<xenos::reg::VGT_INDX_OFFSET>().indx_offset;
  u32 min_index = regs.Get<xenos::reg::VGT_MIN_VTX_INDX>().min_indx;
  u32 max_index = regs.Get<xenos::reg::VGT_MAX_VTX_INDX>().max_indx;

  // The vertex shader run for the vertices, giving their screen-space positions.
  f64 vertices[4][2];
  shader_interpreter_.SetShader(vertex_shader);
  PositionExportSink position_export_sink;
  shader_interpreter_.SetExportSink(&position_export_sink);
  bool vertices_ok = true;
  for (u32 i = 0; i < vertex_count; ++i) {
    u32 vertex_index;
    if (vgt_draw_initiator.source_select == xenos::SourceSelect::kDMA) {
      if (i < vgt_dma_size.num_words) {
        if (vgt_draw_initiator.index_size == xenos::IndexFormat::kInt16) {
          vertex_index = index_buffer_16[i];
        } else {
          vertex_index = index_buffer_32[i];
        }
        vertex_index = xenos::GPUSwap(vertex_index, index_endian) & 0xFFFFFF;
      } else {
        vertex_index = 0;
      }
      if (pa_su_sc_mode_cntl.multi_prim_ib_ena && vertex_index == reset_index) {
        vertices_ok = false;
        break;
      }
    } else {
      vertex_index = i;
    }
    vertex_index =
        std::min(max_index, std::max(min_index, (vertex_index + index_offset) & 0xFFFFFF));

    position_export_sink.Reset();
    shader_interpreter_.GetTempRegisters()[0] = static_cast<f32>(vertex_index);
    shader_interpreter_.Execute();

    if (position_export_sink.GetVertexKill().has_value() &&
        (position_export_sink.GetVertexKill().value() & ~(UINT32_C(1) << 31))) {
      vertices_ok = false;
      break;
    }
    u32 position_mask = position_export_sink.GetPositionMask();
    const f32* position = position_export_sink.GetPosition();
    if ((position_mask & 0b0011) != 0b0011) {
      vertices_ok = false;
      break;
    }
    f32 x = position[0], y = position[1];
    if (!pa_cl_vte_cntl.vtx_xy_fmt) {
      if (!(position_mask & 0b1000) || !(position[3] > 0.0f)) {
        // At or behind the eye: no coverage can be proven.
        vertices_ok = false;
        break;
      }
      x /= position[3];
      y /= position[3];
    }
    if (clipping) {
      if (!(position_mask & 0b0100)) {
        vertices_ok = false;
        break;
      }
      f32 z = pa_cl_vte_cntl.vtx_z_fmt ? position[2] : position[2] / position[3];
      if (!(z >= (pa_cl_clip_cntl.dx_clip_space_def ? 0.0f : -1.0f) && z <= 1.0f)) {
        vertices_ok = false;
        break;
      }
    }
    x = x * viewport_x_scale + viewport_x_offset + vertex_x_offset;
    y = y * viewport_y_scale + viewport_y_offset + vertex_y_offset;
    if (!std::isfinite(x) || !std::isfinite(y)) {
      vertices_ok = false;
      break;
    }
    vertices[i][0] = x;
    vertices[i][1] = y;
  }
  shader_interpreter_.SetExportSink(nullptr);
  if (!vertices_ok) {
    return 0;
  }

  // The polygon: the triangle; for a rectangle, the parallelogram completed by mirroring the vertex
  // opposite to the longest edge (the diagonal) across it, as the host rectangle list expansion
  // does; for a quad, its vertices in boundary order (a strip's last two swapped), which must form
  // a convex polygon for the containment test below to be valid.
  if (is_rectangle) {
    auto edge_length_sq = [&](u32 a, u32 b) {
      f64 dx = vertices[b][0] - vertices[a][0], dy = vertices[b][1] - vertices[a][1];
      return dx * dx + dy * dy;
    };
    f64 len_12 = edge_length_sq(1, 2), len_20 = edge_length_sq(2, 0), len_01 = edge_length_sq(0, 1);
    // c is the vertex opposite to the longest edge (a, b); the order is c, a, a + b - c, b.
    u32 a, b, c;
    if (len_12 > len_20 && len_12 > len_01) {
      a = 1, b = 2, c = 0;
    } else if (len_20 > len_01) {
      a = 2, b = 0, c = 1;
    } else {
      a = 0, b = 1, c = 2;
    }
    f64 polygon[4][2] = {
        {vertices[c][0], vertices[c][1]},
        {vertices[a][0], vertices[a][1]},
        {vertices[a][0] + vertices[b][0] - vertices[c][0],
         vertices[a][1] + vertices[b][1] - vertices[c][1]},
        {vertices[b][0], vertices[b][1]},
    };
    std::memcpy(vertices, polygon, sizeof(polygon));
    vertex_count = 4;
  } else if (vertex_count == 4) {
    if (prim_type == xenos::PrimitiveType::kTriangleStrip) {
      std::swap(vertices[2][0], vertices[3][0]);
      std::swap(vertices[2][1], vertices[3][1]);
    }
    f64 cross_min = 0.0, cross_max = 0.0;
    for (u32 i = 0; i < 4; ++i) {
      const f64* p0 = vertices[i];
      const f64* p1 = vertices[(i + 1) % 4];
      const f64* p2 = vertices[(i + 2) % 4];
      f64 cross = (p1[0] - p0[0]) * (p2[1] - p1[1]) - (p1[1] - p0[1]) * (p2[0] - p1[0]);
      cross_min = std::min(cross_min, cross);
      cross_max = std::max(cross_max, cross);
    }
    if (!(cross_min >= 0.0 || cross_max <= 0.0)) {
      // Concave or self-intersecting (or NaN).
      return 0;
    }
  }

  // The convex polygon contains the rectangle [0, width] x [0, height] if it contains its four
  // corners (and isn't degenerate). Sample positions are strictly inside the pixel rectangle, so
  // the corners being on the polygon's edges is fine regardless of the fill rules. For each edge (a
  // half-plane), the top corners (x, 0) must be inside, and the bottom corners (x, height) give a
  // linear bound on the height.
  f64 area2 = 0.0;
  for (u32 i = 0; i < vertex_count; ++i) {
    const f64* p0 = vertices[i];
    const f64* p1 = vertices[(i + 1) % vertex_count];
    area2 += p0[0] * p1[1] - p1[0] * p0[1];
  }
  if (!(std::fabs(area2) > 0.0)) {
    return 0;
  }
  f64 orientation = area2 > 0.0 ? 1.0 : -1.0;
  f64 height = static_cast<f64>(max_height);
  const f64 corner_xs[2] = {0.0, static_cast<f64>(width)};
  for (u32 i = 0; i < vertex_count; ++i) {
    const f64* p0 = vertices[i];
    const f64* p1 = vertices[(i + 1) % vertex_count];
    f64 ex = p1[0] - p0[0], ey = p1[1] - p0[1];
    for (f64 corner_x : corner_xs) {
      // Inside if (ex * (y - p0.y) - ey * (x - p0.x)) * orientation >= 0, or a * y + b >= 0.
      f64 a = ex * orientation;
      f64 b = (-ex * p0[1] - ey * (corner_x - p0[0])) * orientation;
      if (!(b >= 0.0)) {
        return 0;
      }
      if (a < 0.0) {
        height = std::min(height, -b / a);
      }
    }
  }
  if (!(height >= 1.0)) {
    return 0;
  }
  return static_cast<u32>(std::floor(height));
}

}  // namespace rex::gpu
