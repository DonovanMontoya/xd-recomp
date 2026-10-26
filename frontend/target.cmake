# Loaded through CMAKE_PROJECT_ModernGekko_INCLUDE; keep upstream pinned and clean.
function(xd_add_settings_frontend)
  set(xd_frontend "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
  include("${xd_frontend}/widescreen.cmake")
  include("${xd_frontend}/hooks.cmake")
  include("${xd_frontend}/performance.cmake")
  set(xd_imgui "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/Externals/imgui/imgui/backends")
  add_library(xd-camera SHARED "${xd_frontend}/camera.c")
  target_compile_features(xd-camera PRIVATE c_std_11)
  target_include_directories(xd-camera PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
  set_target_properties(xd-camera PROPERTIES PREFIX "" OUTPUT_NAME "xd-camera")
  if(NOT WIN32)
    target_link_libraries(xd-camera PRIVATE m)
  endif()
  configure_file("${xd_imgui}/../misc/fonts/Karla-Regular.ttf"
    "${CMAKE_CURRENT_BINARY_DIR}/Sys/Resources/XD_Settings.ttf" COPYONLY)
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/Sys/Resources/XD_Fonts.txt" [=[
Karla Regular
Copyright (c) 2011, Jonathan Pinhorn (pinhorn.typedesign@gmail.com),
with Reserved Font Names "Karla" and "Karla Tamil".
SIL OPEN FONT LICENSE Version 1.1 - 26 February 2007

PREAMBLE

The goals of the Open Font License (OFL) are to stimulate
worldwide development of collaborative font projects,
to support the font creation efforts
of academic and linguistic communities,
and to provide a free and open framework
in which fonts may be shared and improved
in partnership with others.

The OFL allows the licensed fonts to be used, studied,
modified and redistributed freely
as long as they are not sold by themselves.
The fonts, including any derivative works,
can be bundled, embedded,
redistributed and/or sold with any software
provided that any reserved names are not used
by derivative works.
The fonts and derivatives, however,
cannot be released under any other type of license.
The requirement for fonts to remain under this license
does not apply to any document
created using the fonts or their derivatives.

DEFINITIONS

"Font Software" refers to the set of files
released by the Copyright Holder(s) under this license
and clearly marked as such.
This may include source files, build scripts and documentation.

"Reserved Font Name" refers to any names specified as such
after the copyright statement(s).

"Original Version" refers to the collection
of Font Software components
as distributed by the Copyright Holder(s).

"Modified Version" refers to any derivative
made by adding to, deleting, or substituting --
in part or in whole --
any of the components of the Original Version,
by changing formats
or by porting the Font Software to a new environment.

"Author" refers to any designer, engineer, programmer,
technical writer or other person
who contributed to the Font Software.

PERMISSION & CONDITIONS

Permission is hereby granted, free of charge,
to any person obtaining a copy of the Font Software,
to use, study, copy, merge, embed, modify, redistribute,
and sell modified and unmodified copies of the Font Software,
subject to the following conditions:

1) Neither the Font Software nor any of its individual components,
in Original or Modified Versions,
may be sold by itself.

2) Original or Modified Versions of the Font Software
may be bundled, redistributed and/or sold with any software,
provided that each copy contains the above copyright notice
and this license.
These can be included either as stand-alone text files,
human-readable headers or in the appropriate
machine-readable metadata fields within text or binary files
as long as those fields can be easily viewed by the user.

3) No Modified Version of the Font Software may use
the Reserved Font Name(s)
unless explicit written permission is granted
by the corresponding Copyright Holder.
This restriction only applies to the primary font name
as presented to the users.

4) The name(s) of the Copyright Holder(s)
or the Author(s) of the Font Software
shall not be used to promote,
endorse or advertise any Modified Version,
except to acknowledge the contribution(s)
of the Copyright Holder(s) and the Author(s)
or with their explicit written permission.

5) The Font Software,
modified or unmodified, in part or in whole,
must be distributed entirely under this license,
and must not be distributed under any other license.
The requirement for fonts to remain under this license
does not apply to any document
created using the Font Software.

TERMINATION

This license becomes null and void
if any of the above conditions are not met.

DISCLAIMER

THE FONT SOFTWARE IS PROVIDED "AS IS",
WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
INCLUDING BUT NOT LIMITED TO
ANY WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT
OF COPYRIGHT, PATENT, TRADEMARK, OR OTHER RIGHT.
IN NO EVENT SHALL THE COPYRIGHT HOLDER BE LIABLE
FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
INCLUDING ANY GENERAL, SPECIAL, INDIRECT,
INCIDENTAL, OR CONSEQUENTIAL DAMAGES,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
ARISING FROM, OUT OF THE USE OR INABILITY TO USE
THE FONT SOFTWARE OR FROM OTHER DEALINGS IN THE FONT SOFTWARE.
]=])
  add_executable(xd-settings
    "${xd_frontend}/main.cpp"
    tools/frontend_config.cpp
    "${xd_imgui}/imgui_impl_sdl3.cpp"
    "${xd_imgui}/imgui_impl_sdlrenderer3.cpp")
  add_dependencies(xd-settings xd-camera)
  target_compile_features(xd-settings PRIVATE cxx_std_23)
  target_compile_definitions(xd-settings PRIVATE MODERNGEKKO_GAMECUBE_CONTROLLERS)
  target_include_directories(xd-settings PRIVATE "${xd_frontend}" tools "${xd_imgui}" "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/Source/Core")
  target_link_libraries(xd-settings PRIVATE imgui common ${_moderngekko_sdl_target})
endfunction()
cmake_language(DEFER CALL xd_add_settings_frontend)
