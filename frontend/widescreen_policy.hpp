#pragma once
#include <algorithm>
#include <cmath>
#include <span>
namespace xd::wide {
struct Point {float x,y;};
constexpr float original_aspect=4.0f/3.0f;
constexpr float target_aspect=16.0f/9.0f;
constexpr float ui_scale=original_aspect/target_aspect;
inline bool perspective_ui_projection(std::span<const float,6> raw,int components) {
  // GS's 2D renderer uses a mirrored 30-degree perspective camera for its
  // flat sprite/text vertices, rather than the default orthographic screen.
  return components==2 && raw[0]<0 && raw[2]>0 &&
         std::abs(raw[1])<.0001f && std::abs(raw[3])<.0001f &&
         std::abs(raw[2]/-raw[0]-original_aspect)<.001f;
}
inline bool fullscreen_corners(std::span<const Point> points) {
  if(points.size()!=4 && points.size()!=6)return false;
  float minx=100,miny=100,maxx=-100,maxy=-100;
  for(const auto& p:points) {
    if(!std::isfinite(p.x) || !std::isfinite(p.y))return false;
    if(std::abs(p.x)<.96f || std::abs(p.y)<.96f ||
       std::abs(p.x)>1.5f || std::abs(p.y)>1.5f)return false;
    minx=std::min(minx,p.x);maxx=std::max(maxx,p.x);miny=std::min(miny,p.y);maxy=std::max(maxy,p.y);
  }
  return minx<-.96f && maxx>.96f && miny<-.96f && maxy>.96f;
}
}
