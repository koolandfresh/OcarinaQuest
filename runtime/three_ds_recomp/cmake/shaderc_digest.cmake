# Each static archive covers the compiler implementation and its build
# flags. Include the GLSL wrapper to invalidate on option/target changes.
set(inputs "shaderc/static/v1/${target}")
foreach(part IN ITEMS shaderc shaderc_util glslang SPIRV SPIRV-Tools-static SPIRV-Tools-opt wrapper)
    file(SHA256 "${${part}}" digest)
    string(APPEND inputs "/${part}=${digest}")
endforeach()
string(SHA256 key "${inputs}")
file(CONFIGURE OUTPUT "${output}" CONTENT "#define TRIAEVUM_SHADERC_DIGEST \"@key@\"\n" @ONLY)
