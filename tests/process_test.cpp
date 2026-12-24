// Starts this program again through xd::spawn_logged, as the launcher starts the
// native port: arguments survive quoting, stdout and stderr append to the log,
// and xd::child_ended reports the exit status without blocking.
#include "setup_client.hpp"
#include <cassert>
#include <chrono>
#include <iostream>
#include <thread>
namespace fs=std::filesystem;
static std::string read(const fs::path& path){std::ifstream f(path,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
static bool wait(xd::Child child,bool& success) {
  for(int i=0;i<3000;i++){if(xd::child_ended(child,success))return true;std::this_thread::sleep_for(std::chrono::milliseconds(10));}
  return false;
}
int main(int argc,char** argv) {
  if(argc>1 && std::string(argv[1])=="--child") {
    for(int i=2;i<argc;i++)std::cout<<"["<<argv[i]<<"]\n";
    std::cerr<<"child stderr\n";
    const char* status=std::getenv("XD_PROCESS_TEST");
    return status?std::atoi(status):9;
  }
  auto q=[](const char* s){return xd::quote_windows_argument(std::string(s));};
  assert(q("plain")=="plain" && q(R"(C:\dir\file.ini)")==R"(C:\dir\file.ini)");
  assert(q("")=="\"\"" && q("two words")=="\"two words\"");
  // Raw strings with quotes stay outside assert(): Visual Studio 2022 cannot stringize them.
  const bool folder=q(R"(C:\Program Files\XD\)")==R"("C:\Program Files\XD\\")";
  const bool quotes=q(R"(say "hi")")==R"("say \"hi\"")" && q(R"(a\\"b)")==R"("a\\\\\"b")";
  assert(folder);assert(quotes);
  assert(xd::quote_windows_argument(std::wstring(L"x y"))==L"\"x y\"");
  auto root=fs::temp_directory_path()/("xd-process-test-"+std::to_string(getpid()));
  fs::remove_all(root);
  fs::path self=fs::absolute(argv[0]);
#ifdef _WIN32
  if(self.extension()!=".exe")self+=".exe";
#endif
  const auto log=root/"Logs/child.log";
  const std::vector<std::string> args={self.string(),"--child","two words",R"(quote"inside)",R"(trailing\)","",R"(back\\slash)",R"(C:\Program Files\XD\)"};
  setenv("XD_PROCESS_TEST","3",1);
  bool success=true;assert(wait(xd::spawn_logged(args,log,"the test child"),success) && !success);
  setenv("XD_PROCESS_TEST","0",1);
  success=false;assert(wait(xd::spawn_logged(args,log,"the test child"),success) && success);
  auto text=read(log);
  // Lines end in \r\n on Windows (text mode), so the brackets delimit each argument.
  for(auto expected:{"[two words]",R"([quote"inside])",R"([trailing\])","[]",R"([back\\slash])",R"([C:\Program Files\XD\])"}) {
    auto at=text.find(expected);assert(at!=std::string::npos);
    assert(text.find(expected,at+1)!=std::string::npos);  // both runs appended
  }
  assert(text.find("child stderr")!=std::string::npos);
  bool refused=false;
  try{xd::spawn_logged({(root/"missing-program").string()},log,"the missing program");}
  catch(const std::runtime_error& e){refused=std::string(e.what()).starts_with("Could not start the missing program");}
#ifndef _WIN32
  // posix_spawn may report a missing program only through the child's exit status.
  if(!refused){bool ok=true;auto child=xd::spawn_logged({(root/"missing-program").string()},log,"the missing program");refused=wait(child,ok) && !ok;}
#endif
  assert(refused);
  // The state scripts/setup.py writes for the launcher (app_state).
  std::istringstream file("running=0\nchecked=1\nstep=4\nprogress=0.2500\nphase=Build the game\nerror=one\\ntwo C:\\\\new\n"
                          "name=First\nname=Second\nextracted=1\nprepared=0\nwarning=w=1\nmissing=Get Git.\twinget\\tinstall\tgit\nmissing=Space\t\t\n");
  const auto state=xd::parse_setup_state(file);
  assert(!state.running && state.checked && state.extracted && !state.prepared && state.step==4 && state.progress==0.25);
  assert(state.phase=="Build the game" && state.error=="one\ntwo C:\\new" && state.steps.size()==2 && state.warnings.at(0)=="w=1");
  assert(state.missing.size()==2 && state.missing[0].command=="winget\tinstall" && state.missing[0].install=="git" && state.missing[1].install.empty());
  fs::remove_all(root);
  std::cout<<"Argument quoting, logged child output, exit polling, start failures and setup state verified.\n";
}
