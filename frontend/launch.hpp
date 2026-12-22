#pragma once
// Starting the game with its output in a log file, and noticing when it ends
// without blocking the launcher. POSIX uses posix_spawn and waitpid; Windows uses
// CreateProcessW and the process handle. start_native() is the launcher's whole
// "Play" path for the native source port, shared with tests/native_launch_check.cpp.
#include "saves.hpp"
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif
namespace xd {
#ifdef _WIN32
using Child=HANDLE;
#else
using Child=pid_t;
#endif
// One argument as CommandLineToArgvW and the Microsoft C runtime read it back:
// quotes only when needed, backslashes doubled only before a quote.
template<class S> S quote_windows_argument(const S& a) {
  using C=typename S::value_type;
  if(!a.empty() && a.find_first_of(S{C(' '),C('\t'),C('\n'),C('\v'),C('"')})==S::npos)return a;
  S out(1,C('"'));
  for(auto it=a.begin();;++it) {
    std::size_t slashes=0;while(it!=a.end() && *it==C('\\')){++it;++slashes;}
    if(it==a.end()){out.append(slashes*2,C('\\'));break;}
    if(*it==C('"')){out.append(slashes*2+1,C('\\'));out.push_back(C('"'));}
    else{out.append(slashes,C('\\'));out.push_back(*it);}
  }
  out.push_back(C('"'));return out;
}
// Starts args[0] (the program) with args, stdout and stderr appended to log.
// what names the program in the error message.
inline Child spawn_logged(const std::vector<std::string>& args,const fs::path& log,const std::string& what) {
  fs::create_directories(log.parent_path());
#ifdef _WIN32
  // Arguments are UTF-8 (the launcher's manifest sets the UTF-8 code page).
  auto wide=[](const std::string& s) {
    if(s.empty())return std::wstring();
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0);
    if(n<=0)throw std::runtime_error("Unusable text in a command argument.");
    std::wstring out(static_cast<std::size_t>(n),L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),out.data(),n);return out;
  };
  auto fail=[&](DWORD code)->Child {
    wchar_t* text=nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER|FORMAT_MESSAGE_FROM_SYSTEM|FORMAT_MESSAGE_IGNORE_INSERTS,nullptr,code,0,reinterpret_cast<wchar_t*>(&text),0,nullptr);
    std::string message="error "+std::to_string(code);
    if(text) {
      int n=WideCharToMultiByte(CP_UTF8,0,text,-1,nullptr,0,nullptr,nullptr);
      if(n>1){message.assign(static_cast<std::size_t>(n),'\0');WideCharToMultiByte(CP_UTF8,0,text,-1,message.data(),n,nullptr,nullptr);message.resize(n-1);}
      LocalFree(text);
    }
    message.erase(message.find_last_not_of(" \r\n.")+1);
    throw std::runtime_error("Could not start "+what+": "+message);
  };
  std::wstring command;
  for(const auto& a:args){if(!command.empty())command+=L' ';command+=quote_windows_argument(wide(a));}
  // Only these two handles are inherited: the log (stdout and stderr) and NUL (stdin).
  SECURITY_ATTRIBUTES inherit{sizeof(inherit),nullptr,TRUE};
  HANDLE output=CreateFileW(log.c_str(),FILE_APPEND_DATA|SYNCHRONIZE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                            &inherit,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
  if(output==INVALID_HANDLE_VALUE)fail(GetLastError());
  HANDLE input=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&inherit,OPEN_EXISTING,0,nullptr);
  if(input==INVALID_HANDLE_VALUE){DWORD code=GetLastError();CloseHandle(output);fail(code);}
  HANDLE handles[]={output,input};SIZE_T size=0;
  InitializeProcThreadAttributeList(nullptr,1,0,&size);
  std::vector<unsigned char> storage(size);auto* attributes=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
  STARTUPINFOEXW startup{};startup.StartupInfo.cb=sizeof(startup);
  startup.StartupInfo.dwFlags=STARTF_USESTDHANDLES;
  startup.StartupInfo.hStdInput=input;startup.StartupInfo.hStdOutput=output;startup.StartupInfo.hStdError=output;
  DWORD error=0;PROCESS_INFORMATION process{};
  if(!InitializeProcThreadAttributeList(attributes,1,0,&size))error=GetLastError();
  else {
    startup.lpAttributeList=attributes;
    if(!UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles,sizeof(handles),nullptr,nullptr))error=GetLastError();
    // No console window: the log file holds the output.
    else if(!CreateProcessW(wide(args[0]).c_str(),command.data(),nullptr,nullptr,TRUE,EXTENDED_STARTUPINFO_PRESENT|CREATE_NO_WINDOW,
                            nullptr,nullptr,&startup.StartupInfo,&process))error=GetLastError();
    DeleteProcThreadAttributeList(attributes);
  }
  CloseHandle(output);CloseHandle(input);
  if(error)fail(error);
  CloseHandle(process.hThread);
  return process.hProcess;
#else
  std::vector<char*> argv;for(auto& a:args)argv.push_back(const_cast<char*>(a.c_str()));argv.push_back(nullptr);
  posix_spawn_file_actions_t actions;posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions,STDOUT_FILENO,log.c_str(),O_WRONLY|O_CREAT|O_APPEND,0600);
  posix_spawn_file_actions_adddup2(&actions,STDOUT_FILENO,STDERR_FILENO);
  pid_t pid=0;int result=posix_spawn(&pid,args[0].c_str(),&actions,nullptr,argv.data(),environ);
  posix_spawn_file_actions_destroy(&actions);
  if(result) throw std::runtime_error("Could not start "+what+": "+std::string(std::strerror(result)));
  return pid;
#endif
}
// Never blocks. Returns true once child has ended (and releases it); success is
// whether it exited normally with status 0.
inline bool child_ended(Child child,bool& success) {
#ifdef _WIN32
  if(WaitForSingleObject(child,0)!=WAIT_OBJECT_0)return false;
  DWORD code=1;success=GetExitCodeProcess(child,&code) && code==0;
  CloseHandle(child);return true;
#else
  int code=0;if(waitpid(child,&code,WNOHANG)!=child)return false;
  success=WIFEXITED(code)&&WEXITSTATUS(code)==0;return true;
#endif
}
// Native source port. Its profile is the "native" folder inside the
// launcher's profile. Play writes native.ini there and starts the port with it;
// the port keeps its own raw memory card and controller profiles, and this never
// writes Dolphin configuration. native_ini() writes absolute disc and card paths,
// so the port's working directory (the launcher's) does not matter. extra is for
// checks only (for example --frames N); Play passes none.
inline Child start_native(const fs::path& native,const fs::path& profile,const Settings& s,const fs::path& game,
                          const std::vector<std::string>& extra={}) {
  const auto user=fs::absolute(profile/"native"),config=user/"native.ini";
  const auto card=fs::absolute(native_card_path(profile,s.option("NativeSlot")));
  fs::create_directories(card.parent_path());
  write_atomic(config,native_ini(s,game,card));
  std::vector<std::string> args={native.string(),"--config",config.string(),"--user",user.string()};
  args.insert(args.end(),extra.begin(),extra.end());
  // The same live directory and XD_* values as the recomp, for Companion and option parity.
  auto live=profile/"Live";fs::create_directories(live);
  for(auto name:{"state.txt","request.txt","result.txt"})fs::remove(live/name);
  setenv("XD_LIVE_DIR",fs::absolute(live).string().c_str(),1);
  s.export_environment();
  return spawn_logged(args,profile/"Logs/native.log","the native port");
}
}
