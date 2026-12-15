# Writes main/<build>/fw_build_version.h with the current build date+time as
# FW_BUILD_VERSION = "YYYY-MM-DD.HHMMSS". Invoked by main/CMakeLists.txt both at
# configure time and on every build, so the OTA version always advances without a
# manual bump and never goes stale under ccache. Pass -DOUT=<path/to/header>.
string(TIMESTAMP _v "%Y-%m-%d.%H%M%S")
file(WRITE "${OUT}" "#pragma once\n#define FW_BUILD_VERSION \"${_v}\"\n")
