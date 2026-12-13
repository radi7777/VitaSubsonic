cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED ENV{VITASDK})
  message(FATAL_ERROR "VITASDK ist nicht gesetzt")
endif()
set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "")
project(VitaSubsonic C)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
set(VITA_TITLEID "VSUB00001")
set(VITA_VERSION "00.40")
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)

file(GLOB HELIX vendor/helix-aac/*.c)
set_source_files_properties(${HELIX} PROPERTIES COMPILE_FLAGS "-w -fwrapv -DARDUINO -I${CMAKE_SOURCE_DIR}/vendor/helix-aac/vita -I${CMAKE_SOURCE_DIR}/vendor/helix-aac")
add_executable(VitaSubsonic src/main.c src/ui.c src/vis.c src/core.c src/cover.c src/sub.c src/json.c
  src/net.c src/stream.c src/player.c src/gfx_vita.c src/plat_vita.c src/offline.c src/local.c src/pod.c src/mp4.c src/search.c src/websetup.c src/bg_vita.c ${HELIX})
target_compile_options(VitaSubsonic PRIVATE -O2 -Wall -Wextra -Wno-unused-function)
target_link_options(VitaSubsonic PRIVATE -Wl,--wrap=abort,--wrap=sceKernelExitProcess)
target_link_libraries(VitaSubsonic
  vita2d freetype png16 jpeg bz2 curl ssl crypto zstd z m pthread
  SceGxm_stub SceDisplay_stub SceCommonDialog_stub SceCtrl_stub SceTouch_stub SceAudio_stub
  SceNet_stub SceNetCtl_stub SceSysmodule_stub ScePower_stub SceRtc_stub
  SceAppMgr_stub SceAppUtil_stub ScePgf_stub ScePvf_stub
  SceIofilemgr_stub SceProcessmgr_stub SceKernelThreadMgr_stub SceKernelModulemgr_stub
  SceSysmem_stub SceLibKernel_stub SceIme_stub SceKernelDmacMgr_stub)

vita_create_self(eboot.bin VitaSubsonic UNSAFE)
# 0x8: laeuft hinter der PS-Taste weiter, 0x80000: kein Standby durch das System, 0x8000: Vorgabe des SDK (src/bg_vita.c)
set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE=0x88008")
vita_create_vpk(VitaSubsonic.vpk ${VITA_TITLEID} eboot.bin
  VERSION ${VITA_VERSION}
  NAME "VitaSubsonic"
  FILE fonts/JetBrainsMono-Regular.ttf fonts/JetBrainsMono-Regular.ttf
  FILE fonts/JetBrainsMono-Bold.ttf fonts/JetBrainsMono-Bold.ttf
  FILE fonts/LICENSE-JetBrainsMono.txt fonts/LICENSE-JetBrainsMono.txt
  FILE vendor/cacert.pem cacert.pem
  FILE sce_sys/icon0.png sce_sys/icon0.png
  FILE sce_sys/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
  FILE sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
  FILE sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml)
