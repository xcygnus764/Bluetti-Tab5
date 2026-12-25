#!/bin/sh
# Parts of the wake word (main/bluetti_wake.cpp), put into components/ by hand: named in
# main/idf_component.yml they would pull every espp part to a newer version.
#   scripts/get_wake_parts.sh <project dir>     then: idf.py build
set -e
cd "$1"; mkdir -p components; cd components
get() { curl -sfL -o x.zip "https://components-file.espressif.com/components/espressif/$1/$2/espressif__$1-v$2.zip"; rm -rf "$3"; mkdir "$3"; unzip -q x.zip -d "$3"; rm -f x.zip "$3/idf_component.yml" "$3/CHECKSUMS.json"; }
get esp-sr 3.0.0 espressif__esp-sr
get esp-dl 3.3.17 espressif__esp-dl
get dl_fft 0.8.1 espressif__dl_fft
get cjson 1.7.19 espressif__cjson
get esp_new_jpeg 1.0.2 esp_new_jpeg
python3 - <<'P'
p='espressif__esp-sr/CMakeLists.txt';s=open(p).read()
for a,b in (('        spiffs\n        cjson\n        )','        spiffs\n        espressif__cjson\n        espressif__dl_fft\n        espressif__esp-dl\n        )'),
 ('    idf_component_get_property(cjson_lib espressif__cjson COMPONENT_LIB)\n','    idf_component_get_property(cjson_lib espressif__cjson COMPONENT_LIB)\n    idf_component_get_property(espdl_lib espressif__esp-dl COMPONENT_LIB)\n'),
 ('        dl_lib\n        $<TARGET_FILE:${dl_fft_lib}>','        dl_lib\n        $<TARGET_FILE:${espdl_lib}>\n        $<TARGET_FILE:${dl_fft_lib}>')):
    assert s.count(a)==1; s=s.replace(a,b)
open(p,'w').write(s)
# the stacks of the engine's two helpers (4 KB, there even when it is off) out of the fast memory
p='espressif__esp-dl/dl/module/src/dl_module_base.cpp';s=open(p).read()
for a,b in (('    StackType_t task_stacks[kWorkerCount][kWorkerStackBytes / sizeof(StackType_t)] = {};\n',''),
 ('struct DualCoreWorkerRuntime {','EXT_RAM_BSS_ATTR alignas(16) static StackType_t s_stacks[kWorkerCount][kWorkerStackBytes / sizeof(StackType_t)];\nstruct DualCoreWorkerRuntime {'),
 ('runtime.task_stacks[i]','s_stacks[i]')):
    assert s.count(a)==1,a; s=s.replace(a,b)
open(p,'w').write('#include "esp_attr.h"\n'+s)
P
# The list that comes with esp-sr 3.0.0 leaves out every Add and Mul routine: the network then
# skips those sums and gives about 0.40 for any sound. Ours names them (and more Conv ones).
cp "$(dirname "$0")/wake_req.yml" espressif__esp-sr/tool/esp-sr-req.yml 2>/dev/null || echo "copy scripts/wake_req.yml to components/espressif__esp-sr/tool/esp-sr-req.yml"
