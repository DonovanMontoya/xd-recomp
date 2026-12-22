#include "widescreen_policy.hpp"
#include <array>
#include <cassert>
#include <limits>
int main() {
  using xd::wide::Point;using xd::wide::fullscreen_corners;
  // A circle drawn in the original UI keeps the same pixel diameter at the
  // same display height, while the scene gains a third more horizontal space.
  constexpr float height=1080, normalized_width=.3f;
  float original_pixels=normalized_width*(height*xd::wide::original_aspect)/2;
  float wide_pixels=normalized_width*xd::wide::ui_scale*(height*xd::wide::target_aspect)/2;
  assert(std::abs(original_pixels-wide_pixels)<.001f);
  assert(std::abs(xd::wide::target_aspect/xd::wide::original_aspect-4.0f/3.0f)<.0001f);
  std::array<float,6> sprite={-2.79904f,0,3.73205f,0,-.00000333334f,-.1f};
  assert(xd::wide::perspective_ui_projection(sprite,2));
  assert(!xd::wide::perspective_ui_projection(sprite,3));
  assert(xd::wide::perspective_ui_shift(sprite,2)==0);
  auto moved=sprite;moved[1]=1.0f/3.0f;
  assert(!xd::wide::perspective_ui_projection(moved,2) && xd::wide::perspective_ui_shift(moved,2)==moved[1]);
  assert(xd::wide::perspective_ui_shift(moved,3)==0);
  auto world=sprite;world[0]=-world[0];
  assert(!xd::wide::perspective_ui_projection(world,2));
  std::array<Point,4> fade={Point{-1,-1},{1,-1},{1,1},{-1,1}};
  assert(fullscreen_corners(fade));
  auto overscan=fade;overscan[2].y=overscan[3].y=1.1f;
  assert(fullscreen_corners(overscan));
  std::array<Point,6> triangles={fade[0],fade[1],fade[2],fade[0],fade[2],fade[3]};
  assert(fullscreen_corners(triangles));
  auto dialog=fade;dialog[0]={-.5f,-1};assert(!fullscreen_corners(dialog));
  auto invalid=fade;invalid[0].x=std::numeric_limits<float>::quiet_NaN();assert(!fullscreen_corners(invalid));
  auto collapsed=fade;for(auto& p:collapsed)p.x=1;assert(!fullscreen_corners(collapsed));
  assert(!fullscreen_corners(std::span(fade.data(),3)));
  // Two quads that split the screen, and the same batch with a gap between them.
  std::array<Point,8> halves{{{-1,1},{0,1},{0,-1},{-1,-1},{0,1},{1,1},{1,-1},{0,-1}}};
  assert(xd::wide::fullscreen_quads(halves));
  auto gap=halves;gap[1].x=gap[2].x=-.5f;assert(!xd::wide::fullscreen_quads(gap));
  assert(!xd::wide::fullscreen_quads(std::span(halves.data(),6)));
  // Scanlines and bands from edge to edge; a line that stops short is ordinary 2D.
  std::array<Point,4> lines{{{-1,-.2f},{1,-.2f},{-1,-.1f},{1,-.1f}}};
  assert(xd::wide::full_width_band(lines));
  lines[3].x=.5f;assert(!xd::wide::full_width_band(lines));
  // The save screen's name panel hangs on the left edge; a dialogue box touches neither.
  std::array<Point,4> panel{{{-1,.76f},{-.04f,.76f},{-.04f,.52f},{-1,.52f}}};
  assert(xd::wide::attached_edges(panel)==1);
  auto mirrored=panel;for(auto& p:mirrored)p.x=-p.x;assert(xd::wide::attached_edges(mirrored)==2);
  auto box=panel;box[0].x=box[3].x=-.92f;assert(xd::wide::attached_edges(box)==0);
  auto icon=panel;icon[1].x=icon[2].x=-.9f;assert(xd::wide::attached_edges(icon)==0);
  auto border=icon;border[2].y=border[3].y=0;assert(xd::wide::attached_edges(border)==1);
  auto picture=panel;picture[2].y=picture[3].y=-1;assert(xd::wide::attached_edges(picture)==0);
  auto slanted=panel;slanted[1].y=.9f;assert(xd::wide::attached_edges(slanted)==0);
  std::array<Point,2> edge{{{-1,-1},{-1,1}}};assert(!xd::wide::full_width_band(edge));
}
