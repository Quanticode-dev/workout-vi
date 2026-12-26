# Turns web/* and data/exercises.json into one C++ file.
# cmake -DROOT=<repo> -DOUT=<file> -P embed.cmake
set(types_html "text/html; charset=utf-8")
set(types_js "text/javascript; charset=utf-8")
set(types_css "text/css; charset=utf-8")
set(types_svg "image/svg+xml")
set(types_webmanifest "application/manifest+json")

function(bytes file name)
    file(READ "${file}" hex HEX)
    string(REGEX REPLACE "(..)" "0x\\1," hex "${hex}")
    set(body "${body}const unsigned char ${name}[] = {${hex}0};\n" PARENT_SCOPE)
endfunction()

set(body "")
set(table "")
set(i 0)
file(GLOB files "${ROOT}/web/*")
foreach(file IN LISTS files)
    get_filename_component(name "${file}" NAME)
    get_filename_component(ext "${file}" LAST_EXT)
    string(SUBSTRING "${ext}" 1 -1 ext)
    if(NOT DEFINED types_${ext})
        message(FATAL_ERROR "No content type for ${name}")
    endif()
    set(url "/${name}")
    if(name STREQUAL "index.html")
        set(url "/")
    endif()
    bytes("${file}" "asset_${i}")
    string(APPEND table "        {\"${url}\", \"${types_${ext}}\", reinterpret_cast<const char*>(asset_${i}), sizeof(asset_${i}) - 1},\n")
    math(EXPR i "${i} + 1")
endforeach()
bytes("${ROOT}/data/exercises.json" "exercises")

file(WRITE "${OUT}" "#include \"assets.hpp\"\n\nnamespace {\n${body}} // namespace\n
namespace wvi {
const std::vector<Asset>& web_assets()
{
    static const std::vector<Asset> assets = {
${table}    };
    return assets;
}
std::string exercise_catalog()
{
    return {reinterpret_cast<const char*>(exercises), sizeof(exercises) - 1};
}
} // namespace wvi\n")
