#pragma once
// XD's mirrored perspective camera draws flat UI in the original 4:3 layout.
// Keep those shapes intact while native camera hooks widen the world view.
#include <cmath>
#include <cstring>
#include <cstdlib>
#include "widescreen_policy.hpp"
#include "Core/Config/ConfigManager.h"
#include "VideoCommon/CPMemory.h"
#include "VideoCommon/NativeVertexFormat.h"
#include "VideoCommon/VertexShaderManager.h"
#include "VideoCommon/VideoConfig.h"
#include "VideoCommon/XFMemory.h"
namespace xd::wide {
inline float preference(const char* name,float fallback,float lo,float hi) {
  const char* raw=std::getenv(name);if(!raw)return fallback;
  char* end;float value=std::strtof(raw,&end);
  return *end || !std::isfinite(value)?fallback:std::clamp(value,lo,hi);
}
inline bool enabled() {
  static const bool wide = std::getenv("XD_WIDESCREEN") && std::strcmp(std::getenv("XD_WIDESCREEN"),"1")==0;
  return wide && g_ActiveConfig.aspect_mode == AspectMode::ForceWide;
}
inline bool requested() {
  return SConfig::GetInstance().GetGameID()=="GXXE01" &&
    (enabled() || preference("XD_UiScale",100,80,120)!=100 || preference("XD_UiEdges",0,0,1)!=0);
}
inline bool screen_ui(const PortableVertexDeclaration& format) {
  const auto raw=std::span<const float,6>(xfmem.projection.rawProjection.data(),6);
  return xfmem.projection.type == ProjectionType::Perspective &&
         perspective_ui_projection(raw,format.position.components);
}
inline bool fullscreen_quad(VertexShaderManager& shader,const u8* begin,const u8* end,
                            const PortableVertexDeclaration& format) {
  if(!begin || !end || format.stride<=0 || format.position.components<2 || format.position.components>3)return false;
  auto count=(end-begin)/format.stride;
  if(count!=4 && count!=6)return false;
  // Native vertex loaders decode positions to host floats.
  std::array<Point,6> corners{};
  std::size_t index=0;
  for(auto* vertex=begin;vertex+format.stride<=end;vertex+=format.stride) {
    float position[3]={},clip[4]={};
    std::memcpy(position,vertex+format.position.offset,format.position.components*sizeof(float));
    u32 matrix=g_main_cp_state.matrix_index_a.PosNormalMtxIdx;
    if(format.posmtx.enable)matrix=vertex[format.posmtx.offset];
    shader.TransformToClipSpace(position,clip,matrix);
    if(!std::isfinite(clip[0]) || !std::isfinite(clip[1]) || std::abs(clip[3])<.0001f)return false;
    corners[index++]={clip[0]/clip[3],clip[1]/clip[3]};
  }
  return fullscreen_corners(std::span(corners.data(),index));
}
inline void correct_ui(VertexShaderManager& shader,bool full_surface,const u8* begin,const u8* end,
                       const PortableVertexDeclaration& format) {
  if(!requested() || !screen_ui(format))return;
  // Fullscreen solid fades and framebuffer copies must still cover the wider
  // scene. Textured artwork and all other UI retain their original proportions.
  if(full_surface && fullscreen_quad(shader,begin,end,format))return;
  const float scale=preference("XD_UiScale",100,80,120)/100;
  float center=0;
  if(enabled() && preference("XD_UiEdges",0,0,1)>0 && begin && end && format.stride>0) {
    std::size_t count=0;
    for(auto* v=begin;v+format.stride<=end;v+=format.stride) {
      float pos[3]={},clip[4]={};std::memcpy(pos,v+format.position.offset,format.position.components*sizeof(float));
      shader.TransformToClipSpace(pos,clip,g_main_cp_state.matrix_index_a.PosNormalMtxIdx);
      if(std::isfinite(clip[0]) && std::abs(clip[3])>.0001f){center+=clip[0]/clip[3];++count;}
    }
    if(count)center/=count;
  }
  for(float& e:shader.constants.projection[0])e*=scale*(enabled()?ui_scale:1);
  for(float& e:shader.constants.projection[1])e*=scale;
  if(std::abs(center)>.25f) {
    float shift=center>0?.12f:-.12f;
    for(int i=0;i<4;i++)shader.constants.projection[0][i]+=shader.constants.projection[3][i]*shift;
  }
  shader.dirty=true;
}
}
