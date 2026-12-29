# Blaze also needs these decoders when a caller links the engine alone.
add_library(kobalt_epub_raster STATIC epub_raster.cpp)
set_target_properties(kobalt_epub_raster PROPERTIES AUTOMOC OFF POSITION_INDEPENDENT_CODE ON)
target_include_directories(kobalt_epub_raster SYSTEM PRIVATE "${prefix}/include")
target_link_libraries(kobalt_epub_raster PRIVATE
    "${prefix}/lib/libavif.a" "${prefix}/lib/libaom.a"
    "${prefix}/lib/libjxl.a" "${prefix}/lib/libjxl_cms.a" "${prefix}/lib/libhwy.a"
    "${prefix}/lib/libbrotlidec.a" "${prefix}/lib/libbrotlicommon.a")

add_library(kobalt_publication STATIC
    book_provider.cpp
    image_policy.cpp
    local_resources.cpp
    native_resources.cpp
    page_estimate.cpp
    publication.cpp
    resource_cache.cpp
    resource_server.cpp
    xhtml_scan.cpp
    zip_resource.cpp
    zip_resource_file.cpp)
set_target_properties(kobalt_publication PROPERTIES AUTOMOC OFF POSITION_INDEPENDENT_CODE ON)
target_link_libraries(kobalt_publication
    PUBLIC ${qt_gui} ${qt}::Network kobalt_model kobalt_platform kobalt_support
    PRIVATE kobalt_epub_raster "${prefix}/lib/libwebpdecoder.a" ${kobalt_freetype_libraries} ${kobalt_zlib})
target_include_directories(kobalt_publication SYSTEM PRIVATE "${prefix}/include" "${prefix}/include/freetype2")
