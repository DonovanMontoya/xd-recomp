// XD_NATIVE_ONLY builds the launcher for the native source port alone,
// without the recomp (which needs ModernGekko). Windows builds are native-only.
#if defined(_WIN32) && !defined(XD_NATIVE_ONLY)
#define XD_NATIVE_ONLY 1
#endif
#include "settings.hpp"
#include "saves.hpp"
#include "game_setup.hpp"
#include "launch.hpp"
#include "setup_client.hpp"
#ifndef XD_NATIVE_ONLY
#include "frontend_config.hpp"
#endif
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>
#include <array>
#include <cmath>
#include <tuple>
#include <fstream>
#include <cerrno>
#include <cstring>
#include <iostream>
#include <mutex>
#ifndef _WIN32
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif
namespace fs=std::filesystem;
struct Paths {fs::path runner,game,module,user,resources,disc,screenshot,control,recovery,native;int screenshot_scale=1, screenshot_page=0, width=1000, height=760;bool pointer_test=false;};
#if defined(__APPLE__) && defined(XD_NATIVE_ONLY)
bool xd_mac_hand_focus(int pid);  // launcher/mac_focus.mm
#endif
static void open_folder(const fs::path& p) {
  fs::create_directories(p);
#ifdef _WIN32
  std::string url="file:///"+fs::absolute(p).generic_string(); SDL_OpenURL(url.c_str());
#else
  std::string url="file://"+p.string(); SDL_OpenURL(url.c_str());
#endif
}
#ifndef XD_NATIVE_ONLY
static pid_t play(const Paths& p,const xd::Settings& s) {
  std::vector<std::string> args={p.runner.string(),"--game",p.game.string(),"--module",p.module.string(),"--user-dir",p.user.string(),"--graphics",s.backend,"--no-mods","--title","Pokemon XD"};
#ifdef __APPLE__
  const char* camera_name="xd-camera.dylib";
#else
  const char* camera_name="xd-camera.so";
#endif
  auto camera=p.runner.parent_path()/camera_name;
  if(!fs::is_regular_file(camera))throw std::runtime_error("Missing XD enhancement component. Run the settings updater again.");
  args.insert(args.end(),{"--mods",camera.string()});
  setenv("XD_WIDESCREEN",s.widescreen?"1":"0",1);
  setenv("XD_60FPS",s.framerate==1?"1":"0",1);
  // The companion page exchanges state and requests with the running game here.
  auto live=p.user/"Live";fs::create_directories(live);
  for(auto name:{"state.txt","request.txt","result.txt"})fs::remove(live/name);
  setenv("XD_LIVE_DIR",fs::absolute(live).c_str(),1);
  s.export_environment();
  if(!p.control.empty())args.insert(args.end(),{"--automation-dir",p.control.string()});
  if(!p.recovery.empty())args.insert(args.end(),{"--load-state",p.recovery.string()});
  std::vector<char*> argv;for(auto& a:args) argv.push_back(a.data());argv.push_back(nullptr);
  fs::create_directories(p.user/"Logs");
  posix_spawn_file_actions_t actions;posix_spawn_file_actions_init(&actions);
  auto log=(p.user/"Logs/runtime.log").string();
  posix_spawn_file_actions_addopen(&actions,STDOUT_FILENO,log.c_str(),O_WRONLY|O_CREAT|O_APPEND,0600);
  posix_spawn_file_actions_adddup2(&actions,STDOUT_FILENO,STDERR_FILENO);
  pid_t pid=0;int result=posix_spawn(&pid,p.runner.c_str(),&actions,nullptr,argv.data(),environ);
  posix_spawn_file_actions_destroy(&actions);
  if(result) throw std::runtime_error("Could not start the game: "+std::string(std::strerror(result)));
  return pid;
}
#endif
// Native source port: xd::start_native (launch.hpp) writes native.ini
// into the profile's "native" folder and starts the port, logging to
// Logs/native.log. Development profile: build/user/native; packaged Mac app:
// its Application Support folder.
static xd::Child play_native(const Paths& p,const xd::Settings& s) {
#ifdef XD_NATIVE_ONLY
  if(p.native.empty() || !fs::is_regular_file(p.game/"sys/main.dol"))throw std::runtime_error("The game isn't set up yet.");
#endif
  return xd::start_native(p.native,p.user,s,p.game);
}
#ifdef XD_NATIVE_ONLY
#ifdef __linux__
static constexpr char ShortcutPlace[]="applications menu";
#else
static constexpr char ShortcutPlace[]="desktop";
#endif
// The checkout this launcher was built in (build/launcher-*), so it can be opened
// without arguments. Empty when it was moved elsewhere.
static fs::path find_checkout() {
  const char* base=SDL_GetBasePath();if(!base)return {};
  std::error_code ec;
  for(auto dir=fs::path(base);;dir=dir.parent_path()) {
    if(fs::is_regular_file(dir/"scripts/setup.py",ec))return dir;
    if(dir==dir.parent_path())return {};
  }
}
#endif
static std::vector<std::string> fields(const std::string& line) {
  std::vector<std::string> out;std::size_t start=0;
  for(std::size_t bar;(bar=line.find('|',start))!=std::string::npos;start=bar+1)out.push_back(line.substr(start,bar-start));
  out.push_back(line.substr(start));return out;
}
static int field_number(const std::vector<std::string>& f,std::size_t i) {
  try{return i<f.size()?std::stoi(f[i]):0;}catch(...){return 0;}
}
// Requests are consumed one at a time by the running game.
static bool send_request(const fs::path& live,const std::string& body,std::string& status) {
  if(fs::exists(live/"request.txt")){status="The game is still handling the previous request.";return false;}
  auto temporary=live/"request.tmp";{std::ofstream f(temporary,std::ios::trunc);f<<body;}
  fs::rename(temporary,live/"request.txt");status="Request sent to the game.";return true;
}
// Galeforce: GameCube indigo carries the play band, XD's pale menu blue is the one
// accent, and settings sit on quiet silver and white surfaces.
namespace ui {
constexpr ImU32 Band=IM_COL32(35,37,90,255),BandRaised=IM_COL32(60,63,150,255),BandText=IM_COL32(240,242,252,255),
  BandMuted=IM_COL32(178,184,220,255),Accent=IM_COL32(139,213,239,255),AccentHover=IM_COL32(172,227,246,255),
  Mist=IM_COL32(237,239,244,255),Paper=IM_COL32(255,255,255,255),Ink=IM_COL32(27,31,51,255),
  Muted=IM_COL32(92,99,120,255),Faint=IM_COL32(150,156,173,255),Line=IM_COL32(228,231,238,255),
  Edge=IM_COL32(207,212,224,255),Indigo=IM_COL32(58,61,153,255),IndigoHover=IM_COL32(76,80,178,255),
  Wash=IM_COL32(234,236,247,255),Danger=IM_COL32(180,35,24,255),DangerWash=IM_COL32(253,237,235,255),
  Success=IM_COL32(47,125,87,255);
inline ImVec4 v(ImU32 c){return ImGui::ColorConvertU32ToFloat4(c);}
inline float dpi=1;
inline void text(const char* s,float size,ImU32 color,bool wrap=true) {
  ImGui::PushFont(nullptr,size);ImGui::PushStyleColor(ImGuiCol_Text,v(color));
  if(wrap)ImGui::TextWrapped("%s",s);else ImGui::TextUnformatted(s);
  ImGui::PopStyleColor();ImGui::PopFont();
}
inline void hint(const char* s){text(s,14,Muted);}
inline void title(const char* s){text(s,24,Ink,false);ImGui::Dummy(ImVec2(0,4*dpi));}
// Settings rows: what an option does on the left, its control on the right.
inline bool rows_open=false;
inline void end_rows(){if(rows_open){ImGui::EndTable();rows_open=false;}}
inline void group(const char* name){end_rows();ImGui::Dummy(ImVec2(0,8*dpi));text(name,15,Indigo,false);}
inline void section(const char* id,const char* name=nullptr) {
  if(name)group(name);else end_rows();
  rows_open=ImGui::BeginTable(id,2,ImGuiTableFlags_BordersInnerH);
  if(!rows_open)return;
  ImGui::TableSetupColumn("about",ImGuiTableColumnFlags_WidthStretch);
  ImGui::TableSetupColumn("control",ImGuiTableColumnFlags_WidthFixed,std::clamp(ImGui::GetContentRegionAvail().x*.42f,220*dpi,340*dpi));
}
inline void row(const char* label,const char* help=nullptr) {
  ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::AlignTextToFramePadding();
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(ImGui::GetStyle().ItemSpacing.x,3*dpi));
  text(label,16,Ink);if(help)hint(help);ImGui::PopStyleVar();
  ImGui::TableNextColumn();ImGui::SetNextItemWidth(-FLT_MIN);
}
// A switch reads as on/off at a glance; ImGui's checkbox reads as an empty field.
inline bool toggle(const char* id,bool& value) {
  const float h=22*dpi,w=40*dpi,frame=ImGui::GetFrameHeight();
  ImGui::SetCursorPosX(ImGui::GetCursorPosX()+std::max(0.0f,ImGui::GetContentRegionAvail().x-w));
  auto pos=ImGui::GetCursorScreenPos();
  bool clicked=ImGui::InvisibleButton(id,ImVec2(w,frame));if(clicked)value=!value;
  bool hovered=ImGui::IsItemHovered();ImVec2 a(pos.x,pos.y+(frame-h)/2),b(pos.x+w,a.y+h);
  auto* d=ImGui::GetWindowDrawList();
  d->AddRectFilled(a,b,ImGui::GetColorU32(v(value?(hovered?IndigoHover:Indigo):(hovered?Faint:Edge))),h/2);
  d->AddCircleFilled(ImVec2(value?b.x-h/2:a.x+h/2,a.y+h/2),h/2-3*dpi,ImGui::GetColorU32(v(Paper)));
  return clicked;
}
// A thin track and round handle, with the value beside it rather than under it.
inline bool slider(const char* id,int& value,int lo,int hi,const char* format) {
  using namespace ImGui;ImGuiWindow* window=GetCurrentWindow();if(window->SkipItems)return false;
  ImGuiContext& g=*GImGui;const ImGuiID item=window->GetID(id);
  const float label_width=92*dpi,width=CalcItemWidth()-label_width,frame=GetFrameHeight();
  const ImRect bb(window->DC.CursorPos,ImVec2(window->DC.CursorPos.x+width,window->DC.CursorPos.y+frame));
  ItemSize(ImRect(bb.Min,ImVec2(bb.Max.x+label_width,bb.Max.y)),g.Style.FramePadding.y);
  if(!ItemAdd(bb,item))return false;
  const bool hovered=ItemHoverable(bb,item,g.LastItemData.ItemFlags),clicked=hovered && IsMouseClicked(0,ImGuiInputFlags_None,item);
  if(clicked || g.NavActivateId==item) {
    if(clicked)SetKeyOwner(ImGuiKey_MouseLeft,item);
    SetActiveID(item,window);SetFocusID(item,window);FocusWindow(window);
    g.ActiveIdUsingNavDirMask|=(1<<ImGuiDir_Left)|(1<<ImGuiDir_Right);
  }
  ImRect grab;const bool changed=SliderBehavior(bb,item,ImGuiDataType_S32,&value,&lo,&hi,"%d",ImGuiSliderFlags_None,&grab);
  if(changed)MarkItemEdited(item);
  RenderNavCursor(bb,item);
  const float y=bb.GetCenter().y,inset=2*dpi+g.Style.GrabMinSize/2,x=grab.GetCenter().x;
  auto* d=window->DrawList;
  d->AddRectFilled(ImVec2(bb.Min.x+inset,y-2*dpi),ImVec2(bb.Max.x-inset,y+2*dpi),GetColorU32(v(Edge)),2*dpi);
  d->AddRectFilled(ImVec2(bb.Min.x+inset,y-2*dpi),ImVec2(x,y+2*dpi),GetColorU32(v(Indigo)),2*dpi);
  d->AddCircleFilled(ImVec2(x,y),9*dpi,GetColorU32(v(Paper)));
  d->AddCircle(ImVec2(x,y),9*dpi,GetColorU32(v(g.ActiveId==item || hovered?IndigoHover:Indigo)),0,2.5f*dpi);
  char label[48];std::snprintf(label,sizeof label,format,value);
  const ImVec2 size=CalcTextSize(label);
  d->AddText(ImVec2(bb.Max.x+label_width-size.x,y-size.y/2),GetColorU32(ImGuiCol_Text),label);
  return changed;
}
// Combos use a light chevron instead of ImGui's solid arrow block.
inline bool open_combo(const char* id,const char* preview,ImGuiComboFlags flags=0) {
  auto* d=ImGui::GetWindowDrawList();const ImVec2 pos=ImGui::GetCursorScreenPos();
  const float width=ImGui::CalcItemWidth(),height=ImGui::GetFrameHeight();
  const bool open=ImGui::BeginCombo(id,"",flags|ImGuiComboFlags_NoArrowButton);
  const auto& pad=ImGui::GetStyle().FramePadding;
  d->PushClipRect(pos,ImVec2(pos.x+width-36*dpi,pos.y+height),true);
  d->AddText(ImVec2(pos.x+pad.x,pos.y+pad.y),ImGui::GetColorU32(ImGuiCol_Text),preview);d->PopClipRect();
  const ImVec2 c(pos.x+width-20*dpi,pos.y+height/2);const ImVec2 chevron[]={{c.x-5*dpi,c.y-2.5f*dpi},{c.x,c.y+2.5f*dpi},{c.x+5*dpi,c.y-2.5f*dpi}};
  d->AddPolyline(chevron,3,ImGui::GetColorU32(v(Muted)),ImDrawFlags_None,1.8f*dpi);
  return open;
}
inline bool combo(const char* id,int& value,const char* const items[],int count) {
  bool changed=false;value=std::clamp(value,0,count-1);
  if(open_combo(id,items[value])) {
    for(int i=0;i<count;i++){if(ImGui::Selectable(items[i],value==i)){value=i;changed=true;}if(value==i)ImGui::SetItemDefaultFocus();}
    ImGui::EndCombo();
  }
  return changed;
}
inline bool filled(const char* label,ImVec2 size,ImU32 fill,ImU32 hover,ImU32 ink) {
  ImGui::PushStyleColor(ImGuiCol_Button,v(fill));ImGui::PushStyleColor(ImGuiCol_ButtonHovered,v(hover));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive,v(fill));ImGui::PushStyleColor(ImGuiCol_Text,v(ink));
  ImGui::PushStyleColor(ImGuiCol_Border,v(fill));
  bool pressed=ImGui::Button(label,size);ImGui::PopStyleColor(5);return pressed;
}
inline bool primary(const char* label,ImVec2 size={0,0}){return filled(label,size,Indigo,IndigoHover,Paper);}
inline bool button(const char* label){return ImGui::Button(label,ImVec2(-FLT_MIN,0));}
// The setup screen's parts. index is the 1-based step being done.
inline void setup_steps(const std::vector<std::string>& steps,int index,bool running,bool failed,double progress,float column,const char* note) {
  auto* list=ImGui::GetWindowDrawList();
  for(int i=0;i<static_cast<int>(steps.size());i++) {
    const bool finished=i+1<index,current=i+1==index;
    const float r=13*dpi;auto pos=ImGui::GetCursorScreenPos();ImVec2 centre(pos.x+r,pos.y+r);
    ImGui::PushFont(nullptr,14);auto number=std::to_string(i+1);auto size=ImGui::CalcTextSize(number.c_str());
    if(finished) {
      list->AddCircleFilled(centre,r,Success);
      list->AddLine(ImVec2(centre.x-5*dpi,centre.y),ImVec2(centre.x-1.5f*dpi,centre.y+4*dpi),Paper,2*dpi);
      list->AddLine(ImVec2(centre.x-1.5f*dpi,centre.y+4*dpi),ImVec2(centre.x+5.5f*dpi,centre.y-4*dpi),Paper,2*dpi);
    } else {
      if(current)list->AddCircleFilled(centre,r,failed?Danger:Indigo);
      else list->AddCircle(centre,r-.75f*dpi,Edge,0,1.5f*dpi);
      list->AddText(ImVec2(centre.x-size.x/2,centre.y-size.y/2),current?Paper:Faint,number.c_str());
    }
    ImGui::PopFont();
    ImGui::SetCursorScreenPos(ImVec2(pos.x+2*r+14*dpi,pos.y+r-ImGui::GetFontSize()/2));
    text(steps[i].c_str(),16,current || finished?Ink:Muted,false);
    ImGui::SetCursorScreenPos(ImVec2(pos.x,pos.y+2*r+10*dpi));
    if(current && running) {
      ImGui::SetCursorScreenPos(ImVec2(pos.x+2*r+14*dpi,pos.y+2*r+2*dpi));ImGui::BeginGroup();
      ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0);ImGui::PushStyleColor(ImGuiCol_FrameBg,v(Wash));
      ImGui::ProgressBar(progress<0?-1.0f*static_cast<float>(ImGui::GetTime()):static_cast<float>(progress),ImVec2(column-2*r-14*dpi,6*dpi),"");
      ImGui::PopStyleColor();ImGui::PopStyleVar();
      hint(note);
      ImGui::EndGroup();ImGui::Dummy(ImVec2(0,6*dpi));
    }
  }
}
inline void problem(const char* message,float column) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg,v(DangerWash));ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(16*dpi,12*dpi));
  ImGui::BeginChild("problem",ImVec2(column,0),ImGuiChildFlags_AutoResizeY|ImGuiChildFlags_AlwaysUseWindowPadding);
  text(message,16,Danger);ImGui::EndChild();
  ImGui::PopStyleVar();ImGui::PopStyleColor();ImGui::Dummy(ImVec2(0,8*dpi));
}
// Returns whether "Choose disc image" was pressed.
inline bool disc_zone(float column,const char* formats) {
  const ImVec2 zone=ImGui::GetCursorScreenPos(),zone_size(column,196*dpi);
  auto* d=ImGui::GetWindowDrawList();const float radius=12*dpi;
  d->AddRectFilled(zone,ImVec2(zone.x+zone_size.x,zone.y+zone_size.y),IM_COL32(247,248,252,255),radius);
  auto dashes=[&](ImVec2 a,ImVec2 b) {
    const float length=std::hypot(b.x-a.x,b.y-a.y),dash=7*dpi,gap=5*dpi;
    for(float t=0;t<length;t+=dash+gap){float e=std::min(t+dash,length);
      d->AddLine(ImVec2(a.x+(b.x-a.x)*t/length,a.y+(b.y-a.y)*t/length),ImVec2(a.x+(b.x-a.x)*e/length,a.y+(b.y-a.y)*e/length),Edge,1.5f*dpi);}
  };
  const ImVec2 z1(zone.x+zone_size.x,zone.y+zone_size.y);
  dashes(ImVec2(zone.x+radius,zone.y),ImVec2(z1.x-radius,zone.y));dashes(ImVec2(zone.x+radius,z1.y),ImVec2(z1.x-radius,z1.y));
  dashes(ImVec2(zone.x,zone.y+radius),ImVec2(zone.x,z1.y-radius));dashes(ImVec2(z1.x,zone.y+radius),ImVec2(z1.x,z1.y-radius));
  const float pi=3.14159265f;
  for(auto [cx,cy,from]:{std::tuple{zone.x+radius,zone.y+radius,pi},{z1.x-radius,zone.y+radius,1.5f*pi},{z1.x-radius,z1.y-radius,0.0f},{zone.x+radius,z1.y-radius,.5f*pi}})
    {d->PathArcTo(ImVec2(cx,cy),radius,from,from+.5f*pi,8);d->PathStroke(Edge,0,1.5f*dpi);}
  ImGui::Dummy(zone_size);const ImVec2 after=ImGui::GetCursorScreenPos();
  auto centred=[&](const char* s,float size,ImU32 color,float y) {
    ImGui::PushFont(nullptr,size);float w=ImGui::CalcTextSize(s).x;ImGui::PopFont();
    ImGui::SetCursorScreenPos(ImVec2(zone.x+(zone_size.x-w)/2,y));text(s,size,color,false);
  };
  const float y=zone.y+(zone_size.y-112*dpi)/2;
  centred("Drop your disc image here",18,Ink,y);
  const float choose=200*dpi;ImGui::SetCursorScreenPos(ImVec2(zone.x+(zone_size.x-choose)/2,y+34*dpi));
  const bool pressed=primary("Choose disc image...",ImVec2(choose,42*dpi));
  centred(formats,14,Muted,y+92*dpi);
  ImGui::SetCursorScreenPos(after);ImGui::Dummy(ImVec2(0,0));
  return pressed;
}
inline void log_panel(const std::vector<std::string>& lines,float column) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg,v(IM_COL32(247,248,251,255)));ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(12*dpi,10*dpi));
  ImGui::BeginChild("setup-log",ImVec2(column,200*dpi),ImGuiChildFlags_Borders|ImGuiChildFlags_AlwaysUseWindowPadding);
  ImGui::PushFont(nullptr,14);for(const auto& line:lines)ImGui::TextUnformatted(line.c_str());ImGui::PopFont();
  if(ImGui::GetScrollY()>=ImGui::GetScrollMaxY())ImGui::SetScrollHereY(1);
  ImGui::EndChild();ImGui::PopStyleVar();ImGui::PopStyleColor();
}
}
static void theme() {
  using namespace ui;auto& s=ImGui::GetStyle();
  s.WindowPadding={0,0};s.FramePadding={11,7};s.ItemSpacing={10,8};s.ItemInnerSpacing={8,6};s.CellPadding={16,12};
  s.FrameRounding=7;s.GrabRounding=5;s.GrabMinSize=14;s.ChildRounding=12;s.PopupRounding=8;s.ScrollbarRounding=6;
  s.WindowBorderSize=0;s.ChildBorderSize=1;s.PopupBorderSize=1;s.FrameBorderSize=1;s.ScrollbarSize=10;s.IndentSpacing=20;
  s.SelectableTextAlign={0,.5f};
  auto* c=s.Colors;
  c[ImGuiCol_Text]=v(Ink);c[ImGuiCol_TextDisabled]=v(Faint);c[ImGuiCol_WindowBg]=v(Mist);
  c[ImGuiCol_ChildBg]=v(Paper);c[ImGuiCol_PopupBg]=v(Paper);c[ImGuiCol_Border]=v(Edge);c[ImGuiCol_BorderShadow]={0,0,0,0};
  c[ImGuiCol_FrameBg]=v(Paper);c[ImGuiCol_FrameBgHovered]=v(IM_COL32(246,247,251,255));c[ImGuiCol_FrameBgActive]=v(Wash);
  c[ImGuiCol_Button]=v(Paper);c[ImGuiCol_ButtonHovered]=v(IM_COL32(244,245,250,255));c[ImGuiCol_ButtonActive]=v(Wash);
  c[ImGuiCol_CheckMark]=v(Indigo);c[ImGuiCol_SliderGrab]=v(Indigo);c[ImGuiCol_SliderGrabActive]=v(IndigoHover);
  c[ImGuiCol_PlotHistogram]=v(Indigo);c[ImGuiCol_Header]=v(Wash);c[ImGuiCol_HeaderHovered]=v(IM_COL32(240,241,249,255));
  c[ImGuiCol_HeaderActive]=v(IM_COL32(222,226,243,255));c[ImGuiCol_Separator]=v(Line);c[ImGuiCol_SeparatorHovered]=v(Edge);
  c[ImGuiCol_ScrollbarBg]={0,0,0,0};c[ImGuiCol_ScrollbarGrab]=v(Edge);c[ImGuiCol_ScrollbarGrabHovered]=v(Faint);
  c[ImGuiCol_ScrollbarGrabActive]=v(Muted);c[ImGuiCol_NavCursor]=v(Indigo);c[ImGuiCol_TextSelectedBg]=ImVec4(.23f,.24f,.60f,.22f);
  c[ImGuiCol_TableHeaderBg]=v(Wash);c[ImGuiCol_TableRowBgAlt]=v(IM_COL32(247,248,251,255));
  c[ImGuiCol_TableBorderLight]=v(Line);c[ImGuiCol_TableBorderStrong]=v(Line);
}
#ifdef _WIN32
// The Windows launcher is a GUI program. Output goes where it is redirected, or
// else into the console it was started from; with neither, a fatal error shows
// in a message box.
static bool errors_visible=false;
#endif
int main(int argc,char** argv) try {
#ifdef _WIN32
  {
    auto redirected=[](DWORD which){DWORD type=GetFileType(GetStdHandle(which));return type==FILE_TYPE_DISK || type==FILE_TYPE_PIPE;};
    const bool out=redirected(STD_OUTPUT_HANDLE),err=redirected(STD_ERROR_HANDLE);
    errors_visible=err;
    if((!out || !err) && AttachConsole(ATTACH_PARENT_PROCESS)) {
      if(!out)std::freopen("CONOUT$","w",stdout);
      if(!err)errors_visible=std::freopen("CONOUT$","w",stderr)!=nullptr;
    }
  }
#endif
  Paths p;
  for(int i=1;i<argc;i++) {
    std::string key=argv[i];
    if(key=="--version"){std::cout<<"XD Settings "<<xd::SettingsVersion<<"\n";std::cout.flush();return 0;}
    if(key=="--pointer-test"){p.pointer_test=true;continue;}
    if(i+1>=argc) throw std::runtime_error("Missing value for "+key);
    fs::path value=argv[++i];
    if(key=="--runner")p.runner=value;else if(key=="--game")p.game=value;
    else if(key=="--module")p.module=value;else if(key=="--user-dir")p.user=value;
    else if(key=="--resources")p.resources=value;else if(key=="--disc")p.disc=value;
    else if(key=="--screenshot")p.screenshot=value;
    else if(key=="--native")p.native=value;
    else if(key=="--screenshot-page")p.screenshot_page=std::stoi(value.string());
    else if(key=="--width")p.width=std::stoi(value.string());
    else if(key=="--height")p.height=std::stoi(value.string());
    else if(key=="--screenshot-scale")p.screenshot_scale=std::stoi(value.string());
    else throw std::runtime_error("Unknown option: "+key);
  }
  if(p.pointer_test && p.screenshot.empty())throw std::runtime_error("--pointer-test requires --screenshot.");
  if(p.width<820 || p.height<680 || p.screenshot_page<0 || p.screenshot_page>10)
    throw std::runtime_error("Window must be at least 820 x 680 and page must be 0 through 10.");
  if(p.screenshot_scale<1 || p.screenshot_scale>3 || (p.screenshot_scale!=1 && p.screenshot.empty()))
    throw std::runtime_error("--screenshot-scale requires --screenshot and a scale from 1 to 3.");
#ifdef XD_NATIVE_ONLY
  const auto checkout=find_checkout();
  if(p.user.empty() && !checkout.empty()) {
    // Opened by itself: the development profile, disc and port build of this checkout.
    for(auto* path:{&p.game,&p.native,&p.screenshot})if(!path->empty())*path=fs::absolute(*path);
    fs::current_path(checkout);p.user=checkout/"build/user";
#ifdef __APPLE__
    p.user/="mac";  // The app setup makes (package_native_mac.py) keeps its saves here.
#endif
  }
#endif
#ifdef XD_NATIVE_ONLY
  if(p.user.empty())throw std::runtime_error("Galeforce can't find the rest of its folder. Keep it inside the folder it came in. On a Mac, also follow step 2 of START HERE.txt.");
#endif
  if(p.user.empty())throw std::runtime_error("A dedicated --user-dir is required.");
#ifdef XD_NATIVE_ONLY
  // No recomp: the native port reads the extracted disc (default extracted/GXXE01
  // under the working directory, as the port itself assumes). Play checks for it.
  xd::setup::Layout layout{{},p.user};
  const bool managed=false;
  auto native_ready=[&]{return !p.native.empty() && fs::is_regular_file(p.game/"sys/main.dol");};
  p.game=fs::absolute(p.game.empty()?fs::path("extracted")/xd::setup::GameId:p.game);
#else
  // Packaged builds prepare the game in the profile; development builds pass it in.
  xd::setup::Layout layout{p.resources,p.user};
  const bool managed=layout.bundled();
  if(managed){if(p.game.empty())p.game=layout.game();if(p.module.empty())p.module=layout.module();}
  for(const auto& path:managed?std::vector<fs::path>{p.runner}:std::vector<fs::path>{p.runner,p.game/"sys/main.dol",p.module})
    if(!fs::is_regular_file(path))throw std::runtime_error("Missing game component: "+path.string());
#endif
  bool ready=!managed || (p.game==layout.game() && p.module==layout.module() ? layout.ready() : fs::is_regular_file(p.module));
  xd::setup::Job job;std::mutex picked_mutex;std::string picked;
  // After an update changes the recompiler, rebuild from the files already extracted.
  if(managed && !p.disc.empty()){ready=false;job.start(layout,p.disc);}
  else if(managed && !ready && fs::is_regular_file(layout.game()/"sys/main.dol"))job.start(layout,{});
  xd::Settings settings=xd::Settings::load(p.user);
#ifdef __APPLE__
  const char* backends[]={"Metal","OGL"};
#else
  const char* backends[]={"Vulkan","OGL"};
#endif
  if(settings.backend!=backends[0] && settings.backend!=backends[1])settings.backend=backends[0];
  if(!SDL_Init(SDL_INIT_VIDEO|SDL_INIT_GAMEPAD))throw std::runtime_error(SDL_GetError());
  // The native port is the default engine when it is found. Without it the launcher
  // uses the recomp, without changing the saved value.
  {const char* base=SDL_GetBasePath();p.native=xd::setup::find_native(p.native,base?fs::path(base):fs::path{});}
#ifdef XD_NATIVE_ONLY
  // Only the native port is offered, so there is no engine choice; Play explains
  // what is missing. Native-only rows (anti-aliasing) always show.
  const bool native_available=true;
  auto native=[&]{return true;};
#else
  const bool native_available=!p.native.empty();
  auto native=[&]{return native_available && settings.backend_kind==1;};
#endif
  float dpi=SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());if(dpi<1)dpi=1;ui::dpi=dpi;
  auto* window=SDL_CreateWindow("Galeforce | Pokémon XD",static_cast<int>(p.width*dpi),static_cast<int>(p.height*dpi),SDL_WINDOW_RESIZABLE|SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if(!window)throw std::runtime_error(SDL_GetError());
  SDL_SetWindowMinimumSize(window,static_cast<int>(820*dpi),static_cast<int>(680*dpi));
  // The dialog callback can run on another thread; it only hands over a path.
  std::pair<std::mutex*,std::string*> picked_target{&picked_mutex,&picked};
  auto choose_disc=[&] {
    static const SDL_DialogFileFilter filters[]={{"GameCube disc images","iso;rvz;gcm;ciso;gcz;wia;nfs"},{"All files","*"}};
    SDL_ShowOpenFileDialog([](void* data,const char* const* files,int) {
      auto* target=static_cast<std::pair<std::mutex*,std::string*>*>(data);
      if(files && files[0]){std::lock_guard lock(*target->first);*target->second=files[0];}
    },&picked_target,window,filters,2,nullptr,false);
  };
  auto* renderer=SDL_CreateRenderer(window,nullptr);
  if(!renderer)throw std::runtime_error(SDL_GetError());
  SDL_SetRenderVSync(renderer,1);
  // Offscreen captures exercise the same logical/pixel-size difference as Retina.
  SDL_Texture* capture=nullptr;
  if(!p.screenshot.empty() && p.screenshot_scale!=1) {
    int width=0,height=0;SDL_GetWindowSize(window,&width,&height);
    capture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA8888,SDL_TEXTUREACCESS_TARGET,
                              width*p.screenshot_scale,height*p.screenshot_scale);
    if(!capture)throw std::runtime_error(SDL_GetError());
  }
  IMGUI_CHECKVERSION();ImGui::CreateContext();
  auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard|ImGuiConfigFlags_NavEnableGamepad;
  ImGui::StyleColorsLight();theme();
#ifdef XD_NATIVE_ONLY
  // The font sits beside the launcher (copied by frontend/launcher/CMakeLists.txt).
  const char* base_path=SDL_GetBasePath();const fs::path launcher_dir=base_path?fs::path(base_path):fs::path{};
  for(const auto& font:{launcher_dir/"Sys/Resources/XD_Settings.ttf"})
#else
  for(const auto& font:{p.runner.parent_path()/"Sys/Resources/XD_Settings.ttf",p.runner.parent_path().parent_path()/"Resources/Sys/Resources/XD_Settings.ttf"})
#endif
    if(fs::is_regular_file(font)){io.Fonts->AddFontFromFileTTF(font.string().c_str(),16.0f);break;}
  ImGui::GetStyle().FontSizeBase=16.0f;ImGui::GetStyle().ScaleAllSizes(dpi);ImGui::GetStyle().FontScaleDpi=dpi;
  ImGui_ImplSDL3_InitForSDLRenderer(window,renderer);ImGui_ImplSDLRenderer3_Init(renderer);
  bool quit=false,dirty=false;xd::Child child{};int frames=0;std::string status="Settings save automatically and apply the next time the game starts.";
  int result=0;  // A setup run for pictures (--disc with --screenshot) reports its failure.
#ifdef XD_NATIVE_ONLY
  // Setup runs scripts/setup.py beside this window (setup_client.hpp). Its screen shows
  // until the game is there, while anything is being built, and after a failure.
  xd::SetupClient builder(checkout,p.user/"Logs/settings.log");
  bool setup_problem=false;ready=native_ready();auto last_look=SDL_GetTicks();
  // --disc starts setup at once. With --screenshot it saves a picture of every step
  // (NAME.0.bmp, NAME.1.bmp, ...) and closes when setup ends: the packaging check.
  const bool setup_capture=!p.disc.empty() && !p.screenshot.empty();int captured=-1,capture_frame=0;
  if(!p.disc.empty()){ready=false;builder.start("start",fs::absolute(p.disc).string());}
  else if(!ready && p.screenshot.empty())builder.check();
#endif
  std::vector<std::pair<std::string,std::string>> controllers;
  std::vector<SDL_Gamepad*> opened_gamepads;int capture_binding=-1;
  p.control=p.user/"Control"/xd::stamp();
  auto last_backup=SDL_GetTicks(),last_recovery=last_backup;
  int active_slot=settings.option("SaveSlot"),active_native_slot=settings.option("NativeSlot");std::string backup_choice;
  struct Binding {const char* key;std::array<char,256> value{};};
  std::vector<Binding> bindings;
  const fs::path pad_path=p.user/"Config/GCPadNew.ini";
  auto load_bindings=[&] {xd::Ini pad(pad_path);for(auto& b:bindings){auto v=pad.get("GCPad1",b.key,"");std::snprintf(b.value.data(),b.value.size(),"%s",v.c_str());}};
  auto backup_pad=[&] {if(fs::exists(pad_path))fs::copy_file(pad_path,pad_path.string()+".backup-"+xd::stamp());};
  for(auto key:{"Device","Buttons/A","Buttons/B","Buttons/X","Buttons/Y","Buttons/Z","Buttons/Start",
      "Triggers/L","Triggers/R","Triggers/L-Analog","Triggers/R-Analog","Main Stick/Up","Main Stick/Down",
      "Main Stick/Left","Main Stick/Right","C-Stick/Up","C-Stick/Down","C-Stick/Left","C-Stick/Right",
      "D-Pad/Up","D-Pad/Down","D-Pad/Left","D-Pad/Right","Rumble/Motor"}) {
    bindings.push_back(Binding{key});
  }
  load_bindings();
  Uint64 last_pads=0;std::string controller;int page=p.screenshot_page;bool show_log=false;
  auto refresh=[&] {
    for(auto* pad:opened_gamepads)SDL_CloseGamepad(pad);opened_gamepads.clear();
    controllers.clear();int count=0;auto* ids=SDL_GetJoysticks(&count);std::map<std::string,int> names;
    for(int i=0;i<count;i++)if(SDL_IsGamepad(ids[i])) {
      if(auto* pad=SDL_OpenGamepad(ids[i]))opened_gamepads.push_back(pad);
      const char* raw=SDL_GetGamepadNameForID(ids[i]);std::string name=raw?raw:"Controller";
      int index=names[name]++;controllers.push_back({name,"SDL/"+std::to_string(index)+"/"+name});
    }
    SDL_free(ids);
  };refresh();
  // Automatic controls follow whichever gamepad is connected when the game starts.
  auto prepare_controls=[&] {
    if(!settings.auto_controls)return;
    refresh();xd::write_automatic_controls(p.user,controllers.empty()?"":controllers.front().second,settings.option("DeadZone"));load_bindings();
  };
  // Card backups and recovery snapshots belong to the recomp; the native port keeps its own card.
  bool launched_native=false;
#if defined(__APPLE__) && defined(XD_NATIVE_ONLY)
  bool focus_game=false;  // hand the keyboard to the game when its window opens
#endif
  auto launch=[&] {
    active_slot=settings.option("SaveSlot");active_native_slot=settings.option("NativeSlot");
    if(native()){child=play_native(p,settings);launched_native=true;}
#ifdef XD_NATIVE_ONLY
    else{(void)prepare_controls;throw std::runtime_error("This launcher starts only the native port.");}
#else
    else{launched_native=false;prepare_controls();child=play(p,settings);}
#endif
    last_backup=last_recovery=SDL_GetTicks();
#if defined(__APPLE__) && defined(XD_NATIVE_ONLY)
    focus_game=true;
#endif
  };
  auto use_custom_controls=[&] {
    settings.auto_controls=false;xd::Ini own(p.user/"xd-settings.ini");own.set("Launcher","Controls","Custom");own.save();
  };
  ImVec2 pointer_toggle{};
  const fs::path live=p.user/"Live";
  xd::Ini live_state(fs::path{});std::vector<std::pair<int,std::string>> move_names;
  struct Edit {int slot=-1,nature=0,ivs[6]{},evs[6]{},moves[4]{};bool shiny=false,ability=false;} edit;
  while(!quit) {
    // SDL mouse events use window points. Rendering uses those same points,
    // with framebuffer density applied only by SDL_SetRenderScale.
    if(p.pointer_test && (frames==2 || frames==3)) {
      SDL_Event motion{};motion.type=SDL_EVENT_MOUSE_MOTION;
      motion.motion.windowID=SDL_GetWindowID(window);motion.motion.x=pointer_toggle.x;motion.motion.y=pointer_toggle.y;
      SDL_PushEvent(&motion);
      SDL_Event button{};button.type=frames==2?SDL_EVENT_MOUSE_BUTTON_DOWN:SDL_EVENT_MOUSE_BUTTON_UP;
      button.button.windowID=SDL_GetWindowID(window);button.button.button=SDL_BUTTON_LEFT;
      button.button.down=frames==2;button.button.x=pointer_toggle.x;button.button.y=pointer_toggle.y;
      SDL_PushEvent(&button);
    }
    SDL_Event event;while(SDL_PollEvent(&event)) {
      if(capture_binding>=0) {
        std::string expression;
        if(event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat) {
          if(event.key.key==SDLK_ESCAPE){capture_binding=-1;continue;}
          expression=SDL_GetKeyName(event.key.key);
#ifdef __APPLE__
          if(expression=="Up" || expression=="Down" || expression=="Left" || expression=="Right")expression+=" Arrow";
#endif
          if(expression=="Left Shift" || expression=="Right Shift")expression="Shift";
          if(expression=="Left Ctrl" || expression=="Right Ctrl")expression="Ctrl";
        } else if(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
          const std::map<int,const char*> names={{SDL_GAMEPAD_BUTTON_SOUTH,"Button A"},{SDL_GAMEPAD_BUTTON_EAST,"Button B"},
            {SDL_GAMEPAD_BUTTON_WEST,"Button X"},{SDL_GAMEPAD_BUTTON_NORTH,"Button Y"},{SDL_GAMEPAD_BUTTON_START,"Start"},
            {SDL_GAMEPAD_BUTTON_BACK,"Back"},{SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,"Shoulder L"},{SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,"Shoulder R"},
            {SDL_GAMEPAD_BUTTON_DPAD_UP,"Pad N"},{SDL_GAMEPAD_BUTTON_DPAD_DOWN,"Pad S"},{SDL_GAMEPAD_BUTTON_DPAD_LEFT,"Pad W"},{SDL_GAMEPAD_BUTTON_DPAD_RIGHT,"Pad E"}};
          if(auto it=names.find(event.gbutton.button);it!=names.end())expression=it->second;
        } else if(event.type==SDL_EVENT_GAMEPAD_AXIS_MOTION && std::abs((int)event.gaxis.value)>22000) {
          switch(event.gaxis.axis){case SDL_GAMEPAD_AXIS_LEFTX:expression=event.gaxis.value>0?"Left X+":"Left X-";break;
            case SDL_GAMEPAD_AXIS_LEFTY:expression=event.gaxis.value<0?"Left Y+":"Left Y-";break;
            case SDL_GAMEPAD_AXIS_RIGHTX:expression=event.gaxis.value>0?"Right X+":"Right X-";break;
            case SDL_GAMEPAD_AXIS_RIGHTY:expression=event.gaxis.value<0?"Right Y+":"Right Y-";break;
            case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:expression="Trigger L";break;case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:expression="Trigger R";break;}
        }
        if(!expression.empty()){std::snprintf(bindings[capture_binding].value.data(),256,"`%s`",expression.c_str());capture_binding=-1;status="Input captured. Apply custom bindings to save it.";continue;}
      }
      if(event.type==SDL_EVENT_DROP_FILE && (managed || !ready) && event.drop.data){std::lock_guard lock(picked_mutex);picked=event.drop.data;}
      ImGui_ImplSDL3_ProcessEvent(&event);
#ifdef XD_NATIVE_ONLY
      // Back from an installer or a download: look again at what this computer has.
      if(event.type==SDL_EVENT_WINDOW_FOCUS_GAINED && !ready && !setup_problem && (builder.python_missing || !builder.state.missing.empty()))builder.check();
#endif
      if(event.type==SDL_EVENT_QUIT){if(child)status="Close the game window before closing settings.";else quit=true;}}
    auto setup=job.status();
#ifdef XD_NATIVE_ONLY
    if(builder.poll()) {
      const bool building=builder.current()=="start";setup_problem=building && !builder.state.error.empty();
      if(building && !setup_problem) {
        const char* base=SDL_GetBasePath();p.native=xd::setup::find_native({},base?fs::path(base):fs::path{});
        page=0;last_look=0;status="Your game is ready. Choose Play when you're set.";
      } else if(builder.current()=="shortcut")status=builder.state.error.empty()?"Added to your "+std::string(ShortcutPlace)+".":builder.state.error;
    }
    if(!child && (!last_look || SDL_GetTicks()-last_look>1000)) {
      last_look=std::max<Uint64>(1,SDL_GetTicks());const char* base=SDL_GetBasePath();
      if(!fs::is_regular_file(p.native))p.native=xd::setup::find_native({},base?fs::path(base):fs::path{});
      ready=native_ready() && !setup_problem && !(builder.working() && builder.current()=="start");
    }
    {
      std::string disc;{std::lock_guard lock(picked_mutex);disc.swap(picked);}
      if(!disc.empty() && !ready && !builder.busy()){setup_problem=false;builder.start("start",disc);}
    }
#endif
    if(managed) {
      std::string disc;{std::lock_guard lock(picked_mutex);disc.swap(picked);}
      if(!disc.empty() && !setup.running && !child){ready=false;job.start(layout,disc);setup=job.status();}
      if(setup.done && !ready){ready=true;page=0;status="Your game is ready. Choose Play when you're set.";}
    }
    if(bool success=false;child && xd::child_ended(child,success)) {
      if(settings.option("BackupMinutes")>0)try {
        if(launched_native)xd::backup_native_card(p.user,active_native_slot);else xd::backup_card(p.user,active_slot);
      }catch(const std::exception& e){std::cerr<<e.what()<<'\n';}
      child={};status=success?"Game closed. Ready to play again.":"The game stopped unexpectedly. Open the log folder for details.";}
#if defined(__APPLE__) && defined(XD_NATIVE_ONLY)
    if(focus_game && (!child || SDL_GetTicks()-last_backup>15000 || xd_mac_hand_focus(child)))focus_game=false;
#endif
    if(child && launched_native)try {
      auto now=SDL_GetTicks();auto interval=settings.option("BackupMinutes");
      if(interval>0 && now-last_backup>=static_cast<Uint64>(interval)*60000){last_backup=now;xd::backup_native_card(p.user,active_native_slot,true);}
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';}
    if(child && !launched_native)try {
      auto now=SDL_GetTicks();auto interval=settings.option("BackupMinutes");
      if(interval>0 && now-last_backup>=static_cast<Uint64>(interval)*60000){xd::backup_card(p.user,active_slot,true);last_backup=now;}
      auto recovery_minutes=settings.option("RecoveryMinutes");
      if(recovery_minutes>0 && now-last_recovery>=static_cast<Uint64>(recovery_minutes)*60000) {
        auto state=xd::Ini(p.control/"status.txt").get("","state","");
        if(state=="running") {
          auto path=p.user/"Recovery"/("slot-"+std::to_string(active_slot+1)+".sav");fs::create_directories(path.parent_path());
          xd::queue_command(p.control,"command=save_state\npath="+fs::absolute(path).string()+"\n");last_recovery=now;
        }
      }
    }catch(const std::exception& e){status=e.what();last_backup=last_recovery=SDL_GetTicks();}
    // Offscreen captures can render a saved companion state without a game.
    const bool live_view=child || (!p.screenshot.empty() && fs::is_regular_file(live/"state.txt"));
    if(live_view && frames%15==0)try {
      live_state=xd::Ini(live/"state.txt");
      if(move_names.empty() && fs::is_regular_file(live/"moves.txt")) {
        std::ifstream f(live/"moves.txt");std::string line;
        while(std::getline(f,line))if(auto eq=line.find('=');eq!=std::string::npos && line[0]!='[')try{move_names.push_back({std::stoi(line.substr(0,eq)),line.substr(eq+1)});}catch(...){}
        std::sort(move_names.begin(),move_names.end(),[](auto& a,auto& b){return a.second<b.second;});
      }
      if(fs::is_regular_file(live/"result.txt")){std::ifstream f(live/"result.txt");std::getline(f,status);fs::remove(live/"result.txt");}
    }catch(const std::exception&){}
    ImGui_ImplSDLRenderer3_NewFrame();ImGui_ImplSDL3_NewFrame();
    if(capture)io.DisplayFramebufferScale=ImVec2(p.screenshot_scale,p.screenshot_scale);
    ImGui::NewFrame();
    auto* viewport=ImGui::GetMainViewport();ImGui::SetNextWindowPos(viewport->WorkPos);ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::Begin("Galeforce",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBringToFrontOnFocus);
    const ImVec2 origin=viewport->WorkPos,area=viewport->WorkSize;
    const float pad=24*dpi,band=80*dpi,footer=52*dpi,top=origin.y+band+20*dpi,bottom=origin.y+area.y-footer;
    auto* draw=ImGui::GetWindowDrawList();
    // The play band: the game, its state, and the one action that matters most.
    draw->AddRectFilled(origin,ImVec2(origin.x+area.x,origin.y+band),ui::Band);
    // The XD monogram is drawn locally; no extracted game assets are needed.
    const ImVec2 mark(origin.x+pad,origin.y+(band-46*dpi)/2);
    draw->AddRectFilled(mark,ImVec2(mark.x+46*dpi,mark.y+46*dpi),ui::BandRaised,11*dpi);
    draw->AddCircle(ImVec2(mark.x+37*dpi,mark.y+9*dpi),3.5f*dpi,ui::Accent,16,1.6f*dpi);
    ImGui::PushFont(nullptr,18);auto monogram=ImGui::CalcTextSize("XD");
    draw->AddText(ImVec2(mark.x+(46*dpi-monogram.x)/2,mark.y+(46*dpi-monogram.y)/2+1*dpi),ui::BandText,"XD");ImGui::PopFont();
    ImGui::SetCursorScreenPos(ImVec2(mark.x+62*dpi,origin.y+17*dpi));ui::text("Galeforce",21,ui::BandText,false);
    ImGui::SetCursorScreenPos(ImVec2(mark.x+62*dpi,origin.y+45*dpi));
#ifdef XD_NATIVE_ONLY
    const bool setting_up=builder.working();
#else
    const bool setting_up=setup.running;
#endif
    ui::text(!ready?(setting_up?"Setting up Pokémon XD: Gale of Darkness":"Pokémon XD: Gale of Darkness needs a one-time setup")
             :child?"Playing Pokémon XD: Gale of Darkness":"Pokémon XD: Gale of Darkness (USA)",14,ui::BandMuted,false);
    if(ready) {
      const ImVec2 play_size(136*dpi,44*dpi);float x=origin.x+area.x-pad-play_size.x;
      if(child && !launched_native) {
        // Recovery snapshots are only available while the recompiled game runs.
        const char* label="Recovery snapshot";float width=ImGui::CalcTextSize(label).x+28*dpi;
        ImGui::SetCursorScreenPos(ImVec2(x-width-12*dpi,origin.y+(band-play_size.y)/2));
        ImGui::PushStyleColor(ImGuiCol_Border,ui::v(ui::BandMuted));
        if(ui::filled(label,ImVec2(width,play_size.y),ui::Band,ui::BandRaised,ui::BandText))try{
          auto path=p.user/"Recovery"/("slot-"+std::to_string(active_slot+1)+".sav");fs::create_directories(path.parent_path());
          xd::queue_command(p.control,"command=save_state\npath="+fs::absolute(path).string()+"\n");
          status="Recovery snapshot requested. Keep saving in game as well.";
        }catch(const std::exception& e){status=e.what();}
        ImGui::PopStyleColor();
      }
      ImGui::SetCursorScreenPos(ImVec2(x,origin.y+(band-play_size.y)/2));
      ImGui::BeginDisabled(child!=0);ImGui::PushFont(nullptr,17);
      if(ui::filled(child?"Playing":"Play",play_size,ui::Accent,ui::AccentHover,ui::Band))try{
        settings.save(p.user);dirty=false;launch();status="The game is running. Close its window to change settings.";
      }catch(const std::exception& e){status=e.what();}
      ImGui::PopFont();ImGui::EndDisabled();
    }
    ImGui::SetCursorScreenPos(ImVec2(origin.x+pad,top));
#ifdef XD_NATIVE_ONLY
    if(!ready) {
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(32*dpi,32*dpi));ImGui::PushStyleColor(ImGuiCol_Border,ui::v(ui::Line));
      ImGui::BeginChild("setup",ImVec2(area.x-2*pad,bottom-top),ImGuiChildFlags_Borders|ImGuiChildFlags_AlwaysUseWindowPadding);
      ImGui::PopStyleColor();ImGui::PopStyleVar();
      const float column=std::min(600*dpi,ImGui::GetContentRegionAvail().x);
      ImGui::SetCursorPosX(ImGui::GetCursorPosX()+(ImGui::GetContentRegionAvail().x-column)/2);
      ImGui::BeginGroup();ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+column);
      const auto& now=builder.state;const bool started=builder.current()=="start" && (builder.working() || setup_problem);
      ui::title("Set up your game");
      ui::text("Galeforce builds Pokémon XD from your own disc so it runs natively on this computer. Nothing is uploaded and no game files are downloaded.",16,ui::Muted);
      ImGui::Dummy(ImVec2(0,10*dpi));
      auto retry=[&](const std::string& what,const std::string& disc={}){setup_problem=false;builder.start(what,disc);};
      if(started && now.step>0)
        ui::setup_steps(now.steps,now.step,builder.working(),setup_problem,now.progress,column,
                        now.step==4?"This is the longest step. It takes a few minutes the first time.":"Keep Galeforce open. If you close it, setup continues from here next time.");
      if(started && builder.working()) {
        if(now.step==0)ui::hint((now.phase+"...").c_str());
        if(ImGui::Button("Cancel setup"))builder.cancel();
      } else if(builder.working()) {
        ui::text((now.phase+"...").c_str(),16,ui::Ink);
        ImGui::ProgressBar(-1.0f*static_cast<float>(ImGui::GetTime()),ImVec2(column,6*dpi),"");
        if(builder.current()!="install-python" && ImGui::Button("Cancel"))builder.cancel();
      } else {
        if(!now.error.empty())ui::problem(now.error.c_str(),column);
        if(checkout.empty()) {
          ui::text("Galeforce can't find the rest of its folder, which setup needs. Keep it inside the folder it came in.",16,ui::Danger);
        } else if(builder.python_missing) {
          ui::text("Python is needed first",18,ui::Ink);
          ui::text("Setup needs Python 3.11 or newer, and it isn't installed on this computer.",16,ui::Muted);
#ifdef _WIN32
          if(ui::primary("Install Python",ImVec2(160*dpi,42*dpi)))builder.install_python();ImGui::SameLine();
#elif defined(__APPLE__)
          if(ui::primary("Get Python",ImVec2(160*dpi,42*dpi)))SDL_OpenURL("https://www.python.org/downloads/macos/");ImGui::SameLine();
#endif
          if(ImGui::Button("Check again",ImVec2(0,42*dpi)))builder.check();
        } else if(!now.missing.empty()) {
          ui::text("This computer needs a few things first",18,ui::Ink);
          for(std::size_t i=0;i<now.missing.size();i++) {
            const auto need=now.missing[i];ImGui::PushID(static_cast<int>(i));ImGui::Dummy(ImVec2(0,2*dpi));
            ui::text(need.text.c_str(),16,ui::Ink);
            if(!need.install.empty()){if(ui::primary("Install",ImVec2(120*dpi,36*dpi)))retry("install-"+need.install);}
            else if(!need.command.empty()){ui::hint(need.command.c_str());if(ImGui::Button("Copy command"))ImGui::SetClipboardText(need.command.c_str());}
            ImGui::PopID();
          }
          ImGui::Dummy(ImVec2(0,4*dpi));
          if(ImGui::Button("Check again"))builder.check();
        } else if(!now.checked) {
          ui::text("Checking this computer...",16,ui::Muted);
        } else if(now.extracted) {
          ui::text("Your disc is already extracted and checked. Setup builds the game from it.",16,ui::Ink);
          if(ui::primary(setup_problem?"Try again":"Build the game",ImVec2(180*dpi,42*dpi)))retry("start");
        } else if(ui::disc_zone(column,"USA version (GXXE01) as .iso, .rvz or .gcm"))choose_disc();
        if(native_ready() && setup_problem){if(ImGui::Button("Back to the game"))setup_problem=false,last_look=0;}
        if(builder.busy())ui::hint("Checking this computer...");
        for(const auto& warning:now.warnings){ImGui::Dummy(ImVec2(0,2*dpi));ui::hint(warning.c_str());}
      }
      if(started) {
        if(builder.working())ImGui::SameLine();
        if(ImGui::Button(show_log?"Hide setup log":"Show setup log"))show_log=!show_log;
        if(show_log)ui::log_panel(now.lines,column);
      }
      ImGui::PopTextWrapPos();ImGui::EndGroup();ImGui::EndChild();
    } else
#endif
    if(managed && !ready) {
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(32*dpi,32*dpi));
      ImGui::PushStyleColor(ImGuiCol_Border,ui::v(ui::Line));
      ImGui::BeginChild("setup",ImVec2(area.x-2*pad,bottom-top),ImGuiChildFlags_Borders|ImGuiChildFlags_AlwaysUseWindowPadding);
      ImGui::PopStyleColor();ImGui::PopStyleVar();
      const float column=std::min(600*dpi,ImGui::GetContentRegionAvail().x);
      ImGui::SetCursorPosX(ImGui::GetCursorPosX()+(ImGui::GetContentRegionAvail().x-column)/2);
      ImGui::BeginGroup();ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+column);
      ui::title("Set up your game");
      ui::text("Galeforce builds Pokémon XD from your own disc so it runs natively on this computer. Nothing is uploaded and no game files are downloaded.",16,ui::Muted);
      ImGui::Dummy(ImVec2(0,14*dpi));
      if(setup.running || setup.failed) {
        // Setup is a real sequence, so its steps are numbered.
        ui::setup_steps({"Check the disc","Extract the game files","Translate the game code","Build native code"},setup.index,setup.running,setup.failed,setup.progress,column,
                        setup.index==4?"This takes a few minutes the first time. Keep Galeforce open.":"Keep Galeforce open.");
        ImGui::Dummy(ImVec2(0,4*dpi));
      }
      if(setup.running) {
        if(ImGui::Button("Cancel setup"))job.cancel();
      } else {
        if(setup.failed) {
          ui::problem(setup.error.c_str(),column);
        }
        // The whole panel accepts a dropped disc image; the zone says so.
        if(ui::disc_zone(column,"USA version (GXXE01) as .iso, .rvz, .gcm, .ciso or .gcz"))choose_disc();
        if(fs::is_regular_file(layout.game()/"sys/main.dol")) {
          ImGui::Dummy(ImVec2(0,4*dpi));
          if(ImGui::Button("Retry with the files already extracted"))job.start(layout,{});
        }
      }
      if(setup.running || setup.failed) {
        ImGui::Dummy(ImVec2(0,10*dpi));
        if(ImGui::Button(show_log?"Hide setup log":"Show setup log"))show_log=!show_log;
        if(show_log) {
          ui::log_panel(job.log(),column);
        }
      }
      ImGui::PopTextWrapPos();ImGui::EndGroup();
      ImGui::EndChild();
    } else {
    const float body_height=bottom-top;
    // Pages are grouped by gaps: setup, the journey, your saves, then game files.
    ImGui::BeginChild("navigation",ImVec2(188*dpi,body_height),ImGuiChildFlags_None,ImGuiWindowFlags_NoBackground);
    const char* pages[]={"Display","Performance","Audio","Controls","Game","Camera","Accessibility","Saves","Cheats","Companion","Game files"};
    // The native port has no camera, accessibility, cheat or Companion options yet.
    auto offered=[&](int i){return native()?i==0 || (i>=2 && i<=4) || i==7 || (i==10 && !managed):i!=10 || managed;};
    if(!offered(page))page=0;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(0,2*dpi));
    for(int i:{0,1,2,3,-1,4,5,6,-1,7,8,9,-1,10}) {
      if(i<0){ImGui::Dummy(ImVec2(0,12*dpi));continue;}
      if(!offered(i))continue;
      ImGui::PushID(i);auto pos=ImGui::GetCursorScreenPos();const ImVec2 size(ImGui::GetContentRegionAvail().x-8*dpi,36*dpi);
      if(ImGui::InvisibleButton("page",size))page=i;
      auto* d=ImGui::GetWindowDrawList();const ImVec2 end(pos.x+size.x,pos.y+size.y);
      if(page==i) {
        d->AddRectFilled(pos,end,ui::Paper,8*dpi);d->AddRect(pos,end,ui::Line,8*dpi);
        d->AddRectFilled(ImVec2(pos.x,pos.y+10*dpi),ImVec2(pos.x+3*dpi,end.y-10*dpi),ui::Indigo,1.5f*dpi);
      } else if(ImGui::IsItemHovered())d->AddRectFilled(pos,end,IM_COL32(228,231,239,255),8*dpi);
      d->AddText(ImVec2(pos.x+16*dpi,pos.y+(size.y-ImGui::GetFontSize())/2),page==i?ui::Ink:IM_COL32(62,69,96,255),pages[i]);
      ImGui::PopID();
    }
    ImGui::PopStyleVar();ImGui::EndChild();ImGui::SameLine(0,12*dpi);
    // Settings apply at launch; only the companion page works while the game runs.
    ImGui::BeginDisabled(child!=0 && page!=9);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(32*dpi,28*dpi));ImGui::PushStyleColor(ImGuiCol_Border,ui::v(ui::Line));
    ImGui::BeginChild("settings",ImVec2(-pad,body_height),ImGuiChildFlags_Borders|ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor();ImGui::PopStyleVar();
    auto choice=[&](const char* label,const char* help,int& value,const char* const items[],int count) {
      ui::row(label,help);ImGui::PushID(label);dirty|=ui::combo("##choice",value,items,count);ImGui::PopID();
    };
    auto slider=[&](const char* label,const char* help,int& value,int lo,int hi,const char* format) {
      ui::row(label,help);ImGui::PushID(label);dirty|=ui::slider("##slider",value,lo,hi,format);ImGui::PopID();
    };
    auto flag=[&](const char* label,const char* help,bool& value) {
      ui::row(label,help);ImGui::PushID(label);if(ui::toggle("##switch",value))dirty=true;ImGui::PopID();
    };
    auto option_toggle=[&](const char* label,const char* key,const char* help=nullptr) {
      bool value=settings.option(key)!=0;flag(label,help,value);settings.option(key)=value;
    };
    auto minutes=[&](const char* key){return settings.option(key)==0?"Off":"Every %d min";};
    auto back_up=[&] {
      try{status=xd::backup_card(p.user,settings.option("SaveSlot")).empty()?"This slot has no save yet.":"Backup created.";}catch(const std::exception& e){status=e.what();}
    };
    if(page==0) {
      ui::title("Display");ui::section("display");
#ifndef XD_NATIVE_ONLY
      if(native_available) {
        const char* kinds[]={"Recomp (older version)","Native"};
        choice("Game engine",settings.backend_kind==1?"The main version, built from the game's source. It keeps its own memory card. Enhancements, cheats and Companion need the older version for now.":"The older recompiled version, with its own memory card. Enhancements, cheats and Companion work here.",settings.backend_kind,kinds,2);
      }
#endif
      if(!native()) {
#ifdef __APPLE__
        ui::row("Renderer","Metal is recommended on Mac.");
#else
        ui::row("Renderer","Vulkan is recommended with a hardware graphics driver.");
#endif
        if(ui::open_combo("##renderer",settings.backend=="OGL"?"OpenGL":settings.backend.c_str())) {
          for(auto* backend:backends)if(ImGui::Selectable(std::string(backend)=="OGL"?"OpenGL":backend,settings.backend==backend)){settings.backend=backend;dirty=true;}
          ImGui::EndCombo();
        }
      }
      const char* aspects[]={"Original 4:3",native()?"Widescreen":"Widescreen 16:9"};int aspect=settings.widescreen?1:0;
      choice("Screen shape",settings.widescreen?(native()?"Shows more of the scene and keeps the interface in proportion. It follows the window, so wider screens fill too.":"Widens the camera and keeps the interface in proportion. Preview: some scenes still need checking."):"The game's original camera and proportions.",aspect,aspects,2);
      settings.widescreen=aspect==1;
      const char* scales[]={"Original (640 x 528)","2x (1280 x 1056)","3x (1920 x 1584)","4x (2560 x 2112)","5x (3200 x 2640)","6x (3840 x 3168)"};
      // The native port renders at N x 640 x 480 for the same choice.
      const char* native_scales[]={"Original (640 x 480)","2x (1280 x 960)","3x (1920 x 1440)","4x (2560 x 1920)","5x (3200 x 2400)","6x (3840 x 2880)"};
      int scale=settings.scale-1;choice("Resolution","Sharper 3D graphics. Higher settings need a faster GPU.",scale,native()?native_scales:scales,6);settings.scale=scale+1;
      flag("Start in fullscreen",native()?"F11 or Alt+Enter switches while you play.":nullptr,settings.fullscreen);
      auto toggle_min=ImGui::GetItemRectMin(),toggle_max=ImGui::GetItemRectMax();
      pointer_toggle={(toggle_min.x+toggle_max.x)/2,(toggle_min.y+toggle_max.y)/2};
      if(!native()) {
      ui::section("interface","Game interface");
      slider("Interface size","Scales the game's menus and HUD. Preview: larger sizes can clip some menus.",settings.option("UiScale"),80,120,"%d%%");
      const char* positions[]={"Centered","Screen edges"};
      choice("HUD position","Screen edges needs widescreen. Preview.",settings.option("UiEdges"),positions,2);
      }
    }
    if(page==1 || (page==0 && native())) {
      if(page==1)ui::title("Performance");
      ui::section("performance",page==0?"Smoothness and quality":nullptr);
      const char* rates[]={"Original",native()?"60 FPS":"60 FPS (preview)"};
      choice("Frame rate",settings.framerate?native()?"Uses XD's own 60 Hz mode everywhere, at normal game speed.":"Uses XD's own 60 Hz mode. Some effects and scenes may run with timing issues.":"Keeps the game's original frame rate, including its 60 FPS scenes.",settings.framerate,rates,2);
      const char* filters[]={"Game default","1x","2x","4x","8x","16x"};int filter=settings.anisotropy+1;
      choice("Texture filtering","Keeps distant and angled surfaces clear.",filter,filters,6);settings.anisotropy=filter-1;
      if(native_available) {
        // Native only: multisample anti-aliasing (1, 2, 4 or 8 samples).
        const char* samples[]={"Off","2x","4x","8x"};int level=settings.msaa>=8?3:settings.msaa>=4?2:settings.msaa>=2?1:0;
        ImGui::BeginDisabled(!native());
        choice("Anti-aliasing (MSAA)",native()?"Smooths jagged edges. Higher settings need a faster GPU.":"Native only.",level,samples,4);
        settings.msaa=1<<level;
        ImGui::EndDisabled();
      }
      if(!native())flag("Vertical sync","Prevents screen tearing. Turn it off to compare performance.",settings.vsync);
      if(!native())flag("Show frame rate and game speed in the title bar","100% speed means normal game time. Lower values slow motion, audio, and input response.",settings.fps);
    }
    if(page==2) {
      ui::title("Audio");ui::section("audio");
      slider("Volume","All game sound.",settings.volume,0,100,"%d%%");
      if(!native()) {
        slider("Music",nullptr,settings.option("Music"),0,100,"%d%%");
        slider("Sound effects",nullptr,settings.option("Effects"),0,100,"%d%%");
        slider("Pokémon cries","Preview.",settings.option("Cries"),0,100,"%d%%");
      }
    }
    if(page==3) {
      ui::title("Controls");
      // The native port has the same keyboard layout built in and maps gamepads itself.
      if(!native()) {
      ui::section("automatic");
      ui::row("Set up controls automatically",settings.auto_controls?"Each time you play, the keyboard and the first connected gamepad both control player 1.":"Your custom controller profile is used as saved.");
      if(bool automatic=settings.auto_controls;ui::toggle("##automatic",automatic)){settings.auto_controls=automatic;if(automatic)backup_pad();dirty=true;}
      }
      ui::group("Keyboard");ImGui::Dummy(ImVec2(0,2*dpi));
      {
        static const std::pair<const char*,const char*> keys[]={{"Arrow keys","Move"},{"X","A"},{"Z","B"},{"C","X"},{"S","Y"},{"D","Z"},{"Q","L"},{"W","R"},
          {"Return","Start"},{"I J K L","C-stick"},{"T F G H","D-pad"}};
        auto* d=ImGui::GetWindowDrawList();const float left=ImGui::GetCursorScreenPos().x,right=left+ImGui::GetContentRegionAvail().x,height=28*dpi;
        ImVec2 at=ImGui::GetCursorScreenPos();ImGui::PushFont(nullptr,14);
        for(auto [key,action]:keys) {
          auto k=ImGui::CalcTextSize(key),a=ImGui::CalcTextSize(action);const float cap=k.x+18*dpi,width=cap+8*dpi+a.x+24*dpi;
          if(at.x+width>right && at.x>left){at.x=left;at.y+=height+8*dpi;}
          d->AddRectFilled(at,ImVec2(at.x+cap,at.y+height),ui::Wash,6*dpi);d->AddRect(at,ImVec2(at.x+cap,at.y+height),ui::Edge,6*dpi);
          d->AddText(ImVec2(at.x+9*dpi,at.y+(height-k.y)/2),ui::Ink,key);
          d->AddText(ImVec2(at.x+cap+8*dpi,at.y+(height-a.y)/2),ui::Muted,action);at.x+=width;
        }
        ImGui::PopFont();ImGui::SetCursorScreenPos(ImVec2(left,at.y+height+6*dpi));ImGui::Dummy(ImVec2(0,0));
      }
      if(native()) {
        ui::section("native-gamepad","Gamepad");
        ui::row("Connected gamepads","Gamepads work without setup and can be connected while you play. Buttons follow their position on a GameCube controller.");
        if(SDL_GetTicks()-last_pads>2000){last_pads=SDL_GetTicks();refresh();}
        if(controllers.empty()){ImGui::AlignTextToFramePadding();ui::text("None connected",16,ui::Muted,false);}
        for(const auto& pad:controllers)ui::text(pad.first.c_str(),16,ui::Ink);
        ui::end_rows();
      } else {
      ui::section("gamepad","Gamepad");
      std::string chosen="Select a gamepad";for(const auto& [name,device]:controllers)if(device==controller)chosen=name;
      ui::row("Connected gamepad","The list updates when you open it.");
      if(ui::open_combo("##controller",chosen.c_str())) {
        if(ImGui::IsWindowAppearing())refresh();
        if(controllers.empty())ImGui::TextDisabled("No gamepad connected");
        for(const auto& [name,device]:controllers)if(ImGui::Selectable(name.c_str(),controller==device))controller=device;
        ImGui::EndCombo();
      }
      ui::row("Use only this gamepad","Turns off automatic controls. Your previous profile is backed up.");
      ImGui::BeginDisabled(controller.empty());
      if(ui::button("Use gamepad"))try {
        backup_pad();
#ifdef XD_NATIVE_ONLY
        throw std::runtime_error("Gamepad profiles apply to the recomp only.");
#else
        std::string error;if(!moderngekko::frontend::GenerateControllerConfig(p.user,controller,&error))throw std::runtime_error(error);
#endif
        load_bindings();use_custom_controls();
        status="Gamepad profile saved. Your previous bindings were backed up.";
      }catch(const std::exception& e){status=e.what();}
      ImGui::EndDisabled();
      slider("Stick dead zone",nullptr,settings.option("DeadZone"),0,50,"%d%%");
      const char* prompts[]={"GameCube","Xbox","PlayStation"};
      choice("Button prompts",settings.option("PromptStyle")==1?"A, B, X and Y match Xbox. Start is Menu; Z is the right bumper.":settings.option("PromptStyle")==2?"A, B, X and Y become Cross, Circle, Square and Triangle. Start is Options; Z is R1.":"A confirms, B cancels, X and Y open other actions. Z is the shoulder button.",settings.option("PromptStyle"),prompts,3);
      ui::end_rows();ImGui::Dummy(ImVec2(0,12*dpi));
      if(ImGui::CollapsingHeader("Custom bindings")) {
        ImGui::Dummy(ImVec2(0,4*dpi));
        ui::hint("Each binding is an input expression such as `Button A`, `Left X+` or `Trigger L`. Record captures a key or button for you. Leave a binding empty to turn it off.");
        ImGui::Dummy(ImVec2(0,4*dpi));
        if(ImGui::Button("Load keyboard defaults")) {
#ifdef __APPLE__
          const char* device="Quartz/0/Keyboard & Mouse";const char* suffix=" Arrow";
#else
          const char* device="XInput2/0/Virtual core pointer";const char* suffix="";
#endif
          std::map<std::string,std::string> defaults={{"Device",device},{"Buttons/A","`X`"},{"Buttons/B","`Z`"},{"Buttons/X","`C`"},{"Buttons/Y","`S`"},{"Buttons/Z","`D`"},{"Buttons/Start","`Return`"},
            {"Triggers/L","`Q`"},{"Triggers/R","`W`"},{"Triggers/L-Analog","`Q`"},{"Triggers/R-Analog","`W`"},
            {"C-Stick/Up","`I`"},{"C-Stick/Down","`K`"},{"C-Stick/Left","`J`"},{"C-Stick/Right","`L`"},
            {"D-Pad/Up","`T`"},{"D-Pad/Down","`G`"},{"D-Pad/Left","`F`"},{"D-Pad/Right","`H`"}};
          for(auto key:{"Up","Down","Left","Right"})defaults[std::string("Main Stick/")+key]="`"+std::string(key)+suffix+"`";
          for(auto& b:bindings)std::snprintf(b.value.data(),256,"%s",defaults[b.key].c_str());
          status="Keyboard defaults loaded. Choose Save bindings to use them.";
        }
        ImGui::SameLine();
        if(ui::primary("Save bindings"))try {
          if(bindings.front().value[0]==0)throw std::runtime_error("Choose a gamepad or load keyboard defaults before saving bindings.");
          backup_pad();xd::Ini pad(pad_path);for(const auto& b:bindings)pad.set("GCPad1",b.key,b.value.data());
          pad.set("GCPad1","Main Stick/Dead Zone",std::to_string(settings.option("DeadZone")));
          pad.set("GCPad1","C-Stick/Dead Zone",std::to_string(settings.option("DeadZone")));pad.save();use_custom_controls();status="Controller 1 bindings saved. Your previous profile was backed up.";
        }catch(const std::exception& e){status=e.what();}
        ui::section("bindings");
        for(std::size_t i=0;i<bindings.size();++i) {
          auto& b=bindings[i];std::string name=b.key;
          for(auto [from,to]:{std::pair{"Buttons/",""},{"Triggers/","Trigger "},{"/"," "}})if(auto at=name.find(from);at!=std::string::npos)name.replace(at,std::strlen(from),to);
          ImGui::PushID(static_cast<int>(i));ui::row(name.c_str());
          if(i==0)ImGui::InputText("##binding",b.value.data(),b.value.size());
          else {
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x-92*dpi);ImGui::InputText("##binding",b.value.data(),b.value.size());ImGui::SameLine(0,8*dpi);
            if(ImGui::Button(capture_binding==(int)i?"Listening":"Record",ImVec2(84*dpi,0))){capture_binding=i;status="Press a key or gamepad button, or move a stick. Escape cancels.";}
          }
          ImGui::PopID();
        }
      }
      ui::end_rows();
      }
    }
    if(page==4) {
      ui::title("Game");ui::section("pace");
      if(native()) {
        const char* paces[]={"Original","1.5x faster","2x faster"};
        choice("Battle pauses","Shortens the waits between battle actions. Animations keep their speed.",settings.option("BattleSpeed"),paces,3);
        const char* texts[]={"Original","Fast"};int text=std::min(settings.option("TextSpeed"),1);
        choice("Dialogue speed",nullptr,text,texts,2);if(text!=std::min(settings.option("TextSpeed"),1))settings.option("TextSpeed")=text;
      } else {
      const char* battle_speeds[]={"Original","1.5x faster (preview)","2x faster (preview)"};
      choice("Battle animations","Speeds up attacks, animations and battle pauses. Music and menus keep normal speed.",settings.option("BattleSpeed"),battle_speeds,3);
      const char* text_speeds[]={"Original","Fast","Instant"};
      choice("Dialogue speed",nullptr,settings.option("TextSpeed"),text_speeds,3);
      option_toggle("Quick startup logos","SkipLogos","Shortens the logo screens at startup.");
      ui::section("snagging","Snagging and purification");
      const char* catch_rates[]={"Original","2x","4x","Always succeeds"};
      choice("Catch and snag rate","Applies to every Poké Ball throw, including snags. The Master Ball is unchanged.",settings.option("CatchRate"),catch_rates,4);
      option_toggle("Shadow Pokémon hold on at 1 HP","SnagRetry","While you have a Poké Ball, your attacks leave an unsnagged Shadow Pokémon at 1 HP, so Miror B. can't take it.");
      const char* purify_speeds[]={"Original","2x faster","4x faster","Opens on the next step"};
      choice("Purification speed","Applies to battles, walking, Call, scents and the Purify Chamber. You still finish at the Relic Stone.",settings.option("PurifySpeed"),purify_speeds,4);
      option_toggle("HM moves can be forgotten","HmForget","Lifts the HM block when learning moves and at the Move Deleter.");
      ui::section("speed","Speed and textures");
      const char* speeds[]={"Normal","1.5x","2x"};
      choice("Game speed","Fast-forwards the whole game, sound included. It doesn't raise the frame rate.",settings.speed,speeds,3);
      flag("Replacement textures","Needs a compatible texture pack in the texture folder. No pack is included.",settings.textures);
      ui::row("Texture folder");if(ui::button("Open folder"))open_folder(p.user/"Load/Textures/GXXE01");
      }
    }
    if(page==5) {
      ui::title("Camera");ui::section("camera");
      slider("Camera distance","Field scenes. Preview.",settings.option("CameraDistance"),75,150,"%d%%");
      slider("Camera sensitivity",nullptr,settings.option("CameraSensitivity"),25,200,"%d%%");
      option_toggle("Free camera (preview)","FreeCamera","Field scenes only. Left stick moves, right stick looks, hold Y to move up and down, R changes the field of view and L slows down. Your character stays still; battles and cutscenes keep their own camera.");
    }
    if(page==6) {
      ui::title("Accessibility");ui::section("access");
      option_toggle("Reduce bright screen filters","ReduceFlashes","Dims bright overlays. It doesn't remove every flashing effect.");
      option_toggle("Turn off move camera shake","ReduceShake");
      option_toggle("High-contrast dialogue","HighContrast","Draws dialogue text in white with its original shadow, including colored words.");
    }
    if(page==7 && native()) {
      ui::title("Saves");ui::section("native-slot");
      const char* slots[]={"Slot 1","Slot 2","Slot 3","Slot 4","Slot 5"};int& slot=settings.option("NativeSlot");
      ui::row("Save slot","Each slot is its own memory card. A new slot starts empty; choose Continue in the game to load one.");
      if(ui::combo("##native-slot",slot,slots,5)){dirty=true;backup_choice.clear();}
      ui::section("native-backups","Backups");
      slider("Back up automatically","While you play and when the game closes. Keeps the last 10 versions of this slot. Backups hold progress you've saved in the game.",settings.option("BackupMinutes"),0,30,minutes("BackupMinutes"));
      ui::row("Back up now");
      if(ui::button("Back up"))try {
        const bool none=!fs::is_regular_file(xd::native_card_path(p.user,slot));
        status=!xd::backup_native_card(p.user,slot).empty()?"Backup created.":none?"This slot has no save yet.":"The last backup is already up to date.";
      }catch(const std::exception& e){status=e.what();}
      auto backups=xd::native_backups(p.user,slot);
      ui::row("Restore a backup",backups.empty()?"No backups for this slot yet.":"Your current save is backed up first.");
      ImGui::BeginDisabled(backups.empty());ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x-92*dpi);
      if(ui::open_combo("##native-backups",backup_choice.empty()?"Choose...":xd::backup_label(backup_choice).c_str())) {
        for(const auto& b:backups){auto id=b.stem().string();if(ImGui::Selectable((xd::backup_label(id)+"##"+id).c_str(),id==backup_choice))backup_choice=id;}
        ImGui::EndCombo();
      }
      ImGui::EndDisabled();ImGui::SameLine(0,8*dpi);
      ImGui::BeginDisabled(backup_choice.empty());
      if(ImGui::Button("Restore",ImVec2(84*dpi,0)))try {
        xd::restore_native_card(p.user,slot,xd::native_backup_root(p.user,slot)/(backup_choice+".raw"));backup_choice.clear();
        status="Backup restored. Your previous save was backed up first.";
      }catch(const std::exception& e){status=e.what();}
      ImGui::EndDisabled();
      ui::section("native-files");ui::row("Save files","Cards are raw GameCube images, which Dolphin can open too.");
      if(ui::button("Open folder"))open_folder(xd::native_card_path(p.user,slot).parent_path());
    }
    if(page==7 && !native()) {
      ui::title("Saves");ui::section("slot");
      const char* slots[]={"Slot 1 (current card)","Slot 2","Slot 3","Slot 4","Slot 5"};
      ui::row("Save slot","Slots 2 to 5 start empty and each has its own memory card. Choose Continue in game to load it.");
      if(ui::combo("##slot",settings.option("SaveSlot"),slots,5)){dirty=true;backup_choice.clear();}
      ui::section("backups","Backups");
      slider("Back up automatically","Keeps the last 10 backups of this slot, including one when the game closes. Backups hold progress you've saved in game.",settings.option("BackupMinutes"),0,30,minutes("BackupMinutes"));
      ui::row("Back up now");
      if(ui::button("Back up"))back_up();
      auto backups=xd::save_backups(p.user,settings.option("SaveSlot"));
      ui::row("Restore a backup",backups.empty()?"No backups for this slot yet.":"Your current save is backed up first.");
      ImGui::BeginDisabled(backups.empty());
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x-92*dpi);
      if(ui::open_combo("##backups",backup_choice.empty()?"Choose...":xd::backup_label(backup_choice).c_str())) {
        for(const auto& b:backups)if(ImGui::Selectable((xd::backup_label(b.filename().string())+"##"+b.filename().string()).c_str()))backup_choice=b.filename().string();ImGui::EndCombo();
      }
      ImGui::EndDisabled();ImGui::SameLine(0,8*dpi);
      ImGui::BeginDisabled(backup_choice.empty());if(ImGui::Button("Restore",ImVec2(84*dpi,0)))try{
        auto root=p.user/"SaveBackups"/("slot-"+std::to_string(settings.option("SaveSlot")+1));
        xd::restore_card(p.user,settings.option("SaveSlot"),root/backup_choice);status="Backup restored. Your previous save was backed up first.";
      }catch(const std::exception& e){status=e.what();}ImGui::EndDisabled();
      ui::section("recovery","Recovery snapshots (preview)");
      slider("Take snapshots","Saves the running game's memory separately. Snapshots only work with this build and don't undo saves already on the memory card. Saving in game is still recommended.",settings.option("RecoveryMinutes"),0,30,minutes("RecoveryMinutes"));
      auto recovery=p.user/"Recovery"/("slot-"+std::to_string(settings.option("SaveSlot")+1)+".sav");
      const bool have_snapshot=fs::is_regular_file(recovery);
      ui::row("Start from a snapshot",native()?"Recomp only.":have_snapshot?"Starts this slot from its latest snapshot. Memory-card saves are unchanged.":"This slot has no snapshot yet.");
      ImGui::BeginDisabled(!have_snapshot || native());if(ui::button("Launch snapshot"))try{
        settings.save(p.user);dirty=false;p.recovery=recovery;launch();p.recovery.clear();status="Snapshot launched. Memory-card saves are unchanged.";
      }catch(const std::exception& e){p.recovery.clear();status=e.what();}ImGui::EndDisabled();
      ui::section("files");ui::row("Save files");if(ui::button("Open folder"))open_folder(p.user);
    }
    if(page==8) {
      ui::title("Cheats");
      ui::hint("Changes made while playing stay only if you save in game. Back up your save before trying cheats.");
      ui::section("cheat-backup");ui::row("Back up this slot");
      if(ui::button("Back up now"))back_up();
      ui::section("progress","Progress");
      const char* exp_rates[]={"Original","2x","4x","8x"};
      choice("EXP multiplier","Shadow Pokémon store boosted EXP until they're purified, as usual.",settings.option("ExpRate"),exp_rates,4);
      option_toggle("Full EXP for the whole party","ExpShare","Every healthy party member gets a full share.");
      ui::section("items","Items and money");
      option_toggle("Items are never used up","InfiniteItems","Covers Poké Balls, battle items, items and TMs used from the bag, and scents. Selling, tossing, storing and held items work normally.");
      option_toggle("Money and Poké Coupons never go down","KeepMoney","The Companion page can set both to 9,999,999 while you play.");
      ui::section("exploration","Exploration");
      option_toggle("No Poké Spot encounters","NoSpotEncounters","Wild Pokémon stop appearing. One already waiting stays until you battle it.");
      option_toggle("Walk through walls (preview)","WalkThroughWalls","Adds a switch to the Companion page. Leaving walkable ground can drop you below the map, so use it briefly and switch it off before saving.");
    }
    if(page==9) {
      ui::title("Companion");
      if(!live_view)ui::text("Start the game to see your party, Shadow Pokémon and battle details here. This page updates while you play.",16,ui::Muted);
      else if(live_state.get("Game","ready","0")!="1")ui::text("Load a save to see your party and Shadow Pokémon.",16,ui::Muted);
      else {
        bool battle=live_state.get("Game","battle","0")=="1";
        ImGui::Text("Money %s    Poké Coupons %s",live_state.get("Game","money","0").c_str(),live_state.get("Game","coupons","0").c_str());
        ImGui::BeginDisabled(battle);
        if(ImGui::Button("Set money and coupons to max"))send_request(live,"command=max_money\n",status);ImGui::SameLine();
        if(ImGui::Button("Open party heart gauges"))send_request(live,"command=purify_party\n",status);
        ImGui::EndDisabled();
        if(live_state.get("Game","walls_available","0")=="1") {
          bool walls=live_state.get("Game","walls","0")=="1";
          if(ImGui::Checkbox("Walk through walls",&walls))send_request(live,std::string("command=walls\nvalue=")+(walls?"1":"0")+"\n",status);
        }
        if(battle) {
          ui::group("Battle");
          for(int i=0;i<8;i++){auto line=live_state.get("Battle","fighter"+std::to_string(i),"");if(line.empty())continue;auto f=fields(line);
            bool mine=f[0]=="player";int status_value=field_number(f,6);
            std::string shadow=field_number(f,5)==0?"":mine || status_value>=3?"  Shadow":status_value==2?"  SHADOW (lost before; snag it now)":"  SHADOW (not yet snagged)";
            ImGui::Text("%s: %s  Lv %d  HP %d/%d%s",mine?"You":"Opponent",f.size()>1?f[1].c_str():"?",field_number(f,2),field_number(f,3),field_number(f,4),shadow.c_str());}
          if(ImGui::BeginTable("moves",7,ImGuiTableFlags_RowBg|ImGuiTableFlags_SizingStretchProp)) {
            for(auto h:{"Move","Type","Category","Power","Accuracy","PP","Against opponent"})ImGui::TableSetupColumn(h);
            ImGui::TableHeadersRow();
            for(int i=0;i<4;i++){auto line=live_state.get("Battle","move"+std::to_string(i),"");if(line.empty())continue;auto f=fields(line);if(f.size()<8)continue;
              int power=field_number(f,2),accuracy=field_number(f,3);double effect=0;try{effect=std::stod(f[7]);}catch(...){}
              ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::TextUnformatted(f[0].c_str());ImGui::TableNextColumn();ImGui::TextUnformatted(f[1].c_str());
              ImGui::TableNextColumn();ImGui::TextUnformatted(power<=0?"Status":field_number(f,4)==1?"Physical":"Special");
              ImGui::TableNextColumn();if(power>1)ImGui::Text("%d",power);else ImGui::TextUnformatted("—");
              ImGui::TableNextColumn();if(accuracy>0)ImGui::Text("%d",accuracy);else ImGui::TextUnformatted("—");
              ImGui::TableNextColumn();ImGui::Text("%d/%d",field_number(f,5),field_number(f,6));
              ImGui::TableNextColumn();ImGui::TextUnformatted(power<=0?"":effect==0?"No effect":effect>=4?"4x super effective":effect>=2?"Super effective":effect<=.25?"1/4 damage":effect<1?"Not very effective":"Normal");}
            ImGui::EndTable();
          }
          ui::hint("Type effectiveness uses the opponent's current types. Abilities, weather, and held items can still change the result.");
        }
        ui::group("Shadow Pokémon");
        int counts[5]{};std::vector<std::string> lost,waiting;
        for(int i=1;i<128;i++){auto line=live_state.get("Shadows","shadow"+std::to_string(i),"");if(line.empty())continue;auto f=fields(line);
          int value=std::clamp(field_number(f,1),0,4);counts[value]++;if(value==2)lost.push_back(f[0]);if(value==3)waiting.push_back(f[0]+" ("+std::to_string(std::max(0,field_number(f,2)))+"/"+std::to_string(field_number(f,3))+")");}
        ImGui::Text("Snagged %d, purified %d, lost to Miror B. %d, seen %d, not met %d",counts[3]+counts[4],counts[4],counts[2],counts[1],counts[0]);
        if(!lost.empty()&&ImGui::TreeNode("Lost Shadow Pokémon (Miror B. may have them)")){for(auto& n:lost)ImGui::BulletText("%s",n.c_str());ImGui::TreePop();}
        if(!waiting.empty()&&ImGui::TreeNode("Snagged, awaiting purification (heart gauge)")){for(auto& n:waiting)ImGui::BulletText("%s",n.c_str());ImGui::TreePop();}
        ui::group("Party");
        static const char* natures[]={"Hardy","Lonely","Brave","Adamant","Naughty","Bold","Docile","Relaxed","Impish","Lax","Timid","Hasty","Serious","Jolly","Naive","Modest","Mild","Quiet","Bashful","Rash","Calm","Gentle","Sassy","Careful","Quirky"};
        static const char* stats[]={"HP","Attack","Defense","Sp. Atk","Sp. Def","Speed"};
        for(int i=0;i<6;i++){auto line=live_state.get("Party","party"+std::to_string(i),"");if(line.empty())continue;auto f=fields(line);if(f.size()<25)continue;
          ImGui::PushID(i);
          std::string label=(f[1].empty() || f[1]==f[0]?f[0]:f[1]+" ("+f[0]+")")+"  Lv "+f[2]+"  HP "+f[3]+"/"+f[4]+"  "+natures[std::clamp(field_number(f,5),0,24)]+(field_number(f,6)?"  Shiny":"");
          if(field_number(f,8)>=0)label+="  Heart gauge "+f[8];
          ImGui::TextUnformatted(label.c_str());ImGui::SameLine();
          ImGui::BeginDisabled(battle);
          if(ImGui::SmallButton(edit.slot==i?"Close editor":"Edit")){
            if(edit.slot==i)edit.slot=-1;else{edit.slot=i;edit.nature=field_number(f,5);edit.shiny=field_number(f,6);edit.ability=field_number(f,7);
              for(int s=0;s<6;s++){edit.ivs[s]=field_number(f,9+s);edit.evs[s]=field_number(f,15+s);}
              for(int s=0;s<4;s++)try{edit.moves[s]=std::stoi(f[21+s]);}catch(...){edit.moves[s]=0;}}
          }
          ImGui::EndDisabled();
          if(edit.slot==i && !battle) {
            ImGui::Indent();
            ImGui::TextUnformatted("Nature");ImGui::SetNextItemWidth(-FLT_MIN);ui::combo("##nature",edit.nature,natures,25);
            ImGui::Checkbox("Shiny",&edit.shiny);ImGui::SameLine();ImGui::Checkbox("Second ability",&edit.ability);
            int total=0;for(int s=0;s<6;s++)total+=edit.evs[s];
            ImGui::TextUnformatted("IVs (0-31)");
            for(int s=0;s<6;s++){ImGui::PushID(s);ImGui::SetNextItemWidth(-1);ImGui::SliderInt("##iv",&edit.ivs[s],0,31,(std::string(stats[s])+" %d").c_str());ImGui::PopID();}
            ImGui::Text("EVs (0-255 each, %d/510 total)",total);
            for(int s=0;s<6;s++){ImGui::PushID(10+s);ImGui::SetNextItemWidth(-1);ImGui::SliderInt("##ev",&edit.evs[s],0,255,(std::string(stats[s])+" %d").c_str());ImGui::PopID();}
            ImGui::TextUnformatted("Moves");
            for(int s=0;s<4;s++){ImGui::PushID(20+s);std::string current="(none)";
              for(auto& [id,name]:move_names)if(id==edit.moves[s])current=name;
              if(edit.moves[s] && current=="(none)")current="Move "+std::to_string(edit.moves[s]);
              ImGui::SetNextItemWidth(-1);
              if(ui::open_combo("##move",current.c_str(),ImGuiComboFlags_HeightLarge)){
                if(ImGui::Selectable("(none)",edit.moves[s]==0))edit.moves[s]=0;
                for(auto& [id,name]:move_names)if(ImGui::Selectable((name+"##"+std::to_string(id)).c_str(),edit.moves[s]==id))edit.moves[s]=id;
                ImGui::EndCombo();}
              ImGui::PopID();}
            ImGui::BeginDisabled(total>510);
            if(ImGui::Button("Apply to this Pokémon")) {
              std::string body="command=edit\nslot="+std::to_string(i)+"\nnature="+std::to_string(edit.nature)+"\nshiny="+(edit.shiny?"1":"0")+"\nability="+(edit.ability?"1":"0")+"\nivs=";
              for(int s=0;s<6;s++)body+=std::to_string(edit.ivs[s])+(s<5?",":"\nevs=");
              for(int s=0;s<6;s++)body+=std::to_string(edit.evs[s])+(s<5?",":"\nmoves=");
              for(int s=0;s<4;s++)body+=std::to_string(edit.moves[s])+(s<3?",":"\n");
              send_request(live,body,status);
            }
            ImGui::EndDisabled();
            ui::hint("Changing nature or shininess picks a new personality value with the same gender. Stats are recalculated. Unpurified Shadow Pokémon cannot be edited. Save in game to keep changes.");
            ImGui::Unindent();
          }
          ImGui::PopID();
        }
      }
    }
#ifdef XD_NATIVE_ONLY
    if(page==10) {
      ui::title("Game files");ui::section("native-game");
      ui::row("Pokémon XD: Gale of Darkness (USA)",("Extracted in "+p.game.string()).c_str());
      if(ui::button("Open folder"))open_folder(p.game);
      ui::row("Update or rebuild","Setup rebuilds only what changed. Saves and settings stay as they are. Close the game first.");
      ImGui::BeginDisabled(builder.busy() || checkout.empty());
      if(ui::button("Update or rebuild")){builder.start("start");ready=false;}
      ui::row("Shortcut",("Add Galeforce to your "+std::string(ShortcutPlace)+".").c_str());
      if(ui::button("Add shortcut"))builder.start("shortcut");
      ImGui::EndDisabled();
    }
#endif
    if(page==10 && managed) {
      ui::title("Game files");ui::section("files");
      std::string where=layout.root().string();
#ifdef _WIN32
      if(const char* home=std::getenv("USERPROFILE");home && *home && where.starts_with(home))where="%USERPROFILE%"+where.substr(std::strlen(home));
#else
      if(const char* home=std::getenv("HOME");home && *home && where.starts_with(home))where="~"+where.substr(std::strlen(home));
#endif
      ui::row("Pokémon XD: Gale of Darkness (USA)",("Prepared in "+where).c_str());
      if(ui::button("Open folder"))open_folder(layout.root());
      ui::row("Rebuild native code","Translates and builds the game again from your extracted disc. Saves and settings stay as they are.");
      if(ui::button("Rebuild")){ready=false;job.start(layout,{});}
      ui::row("Use a different disc","Your current game files are replaced only after the new disc checks out.");
      if(ui::button("Choose disc image..."))choose_disc();
    }
    ui::end_rows();
    ImGui::EndChild();ImGui::EndDisabled();
    // Settings save as they change and apply the next time the game starts.
    if(dirty && !child && !ImGui::IsAnyItemActive())try{settings.save(p.user);dirty=false;status="Saved. Changes apply the next time the game starts.";}
    catch(const std::exception& e){status=e.what();}
    }
    {
      const char* logs="Open logs";const float logs_width=ImGui::CalcTextSize(logs).x+2*ImGui::GetStyle().FramePadding.x;
      const auto version=std::string("Version ")+xd::SettingsVersion;
      ImGui::PushFont(nullptr,14);const float version_width=ImGui::CalcTextSize(version.c_str()).x;ImGui::PopFont();
      const float right=origin.x+area.x-pad,text_y=bottom+(footer-14*dpi)/2-1*dpi;
      ImGui::SetCursorScreenPos(ImVec2(origin.x+pad,text_y));
      ImGui::PushClipRect(ImVec2(origin.x+pad,bottom),ImVec2(right-logs_width-version_width-32*dpi,bottom+footer),true);
      if(ready)ui::text(status.c_str(),14,ui::Muted,false);ImGui::PopClipRect();
      ImGui::SetCursorScreenPos(ImVec2(right-logs_width-version_width-16*dpi,text_y));ui::text(version.c_str(),14,ui::Faint,false);
      ImGui::SetCursorScreenPos(ImVec2(right-logs_width,bottom+(footer-ImGui::GetFrameHeight())/2));
      if(ImGui::Button(logs))open_folder(p.user/"Logs");
    }
    ImGui::End();ImGui::Render();
    if(capture)SDL_SetRenderTarget(renderer,capture);
    // Geometry and clip rectangles must share the logical-to-pixel transform.
    // The SDL renderer backend detects this scale and avoids scaling clips twice.
    SDL_SetRenderScale(renderer,io.DisplayFramebufferScale.x,io.DisplayFramebufferScale.y);
    SDL_SetRenderDrawColor(renderer,14,18,28,255);SDL_RenderClear(renderer);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(),renderer);
    std::string picture;
#ifdef XD_NATIVE_ONLY
    if(setup_capture) {
      const int step=builder.busy()?builder.state.step:99;
      if(step!=captured){captured=step;capture_frame=frames+40;}
      if(frames==capture_frame)picture=p.screenshot.string()+"."+(step==99?"end":std::to_string(step))+".bmp";
      if(!picture.empty() && step==99){quit=true;if(!builder.state.error.empty())std::cerr<<builder.state.error<<'\n';
        result=ready?0:1;}
    } else
#endif
    if(!p.screenshot.empty() && frames==(p.pointer_test?10:5)){picture=p.screenshot.string();quit=true;}
    if(!picture.empty()) {
      auto* pixels=SDL_RenderReadPixels(renderer,nullptr);
      if(!pixels || !SDL_SaveBMP(pixels,picture.c_str()))throw std::runtime_error(SDL_GetError());
      SDL_DestroySurface(pixels);
    }
    if(capture)SDL_SetRenderTarget(renderer,nullptr);
    SDL_RenderPresent(renderer);++frames;SDL_Delay(10);
  }
  if(p.pointer_test && (!settings.fullscreen || dirty || !xd::Settings::load(p.user).fullscreen))
    throw std::runtime_error("Pointer test failed: the fullscreen switch did not register and save.");
  if(dirty)try{settings.save(p.user);}catch(const std::exception& e){std::cerr<<e.what()<<'\n';}
  ImGui_ImplSDLRenderer3_Shutdown();ImGui_ImplSDL3_Shutdown();ImGui::DestroyContext();SDL_DestroyTexture(capture);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(window);for(auto* pad:opened_gamepads)SDL_CloseGamepad(pad);SDL_Quit();return result;
}catch(const std::exception& e){
  std::cerr<<e.what()<<'\n';
#ifdef _WIN32
  if(!errors_visible)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"Galeforce",e.what(),nullptr);
#elif defined(__APPLE__) && defined(XD_NATIVE_ONLY)
  if(argc==1)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"Galeforce",e.what(),nullptr);  // Opened from Finder.
#endif
  return 1;
}
