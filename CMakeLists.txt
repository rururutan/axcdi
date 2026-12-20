cmake_minimum_required(VERSION 3.20)
project(axcdi LANGUAGES C CXX)
if(NOT MINGW OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Use the MSYS2 UCRT64 toolchain.")
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(PkgConfig REQUIRED)
pkg_check_modules(GLIB REQUIRED gio-2.0 gmodule-2.0)
set(MIRAGE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cdemu/libmirage" CACHE PATH "libmirage source tree")
if(NOT EXISTS "${MIRAGE_SOURCE}/mirage/mirage.c")
  message(FATAL_ERROR "Initialize the submodules with: git submodule update --init --recursive")
endif()
set(MIRAGE_SOVERSION_MAJOR 12)
set(MIRAGE_SOVERSION_MINOR 1)
set(MIRAGE_SOVERSION_PATCH 0)
set(MIRAGE_PLUGIN_DIR "")
set(CMAKE_INSTALL_FULL_DATADIR "")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mirage")
configure_file("${MIRAGE_SOURCE}/mirage/config.h.in" mirage/config.h)
function(configure_mirage_version)
  set(PROJECT_VERSION 3.3.3)
  set(PROJECT_VERSION_MAJOR 3)
  set(PROJECT_VERSION_MINOR 3)
  set(PROJECT_VERSION_PATCH 3)
  configure_file("${MIRAGE_SOURCE}/mirage/version.h.in" mirage/version.h)
endfunction()
configure_mirage_version()

# Register the built-in parser types before libmirage enumerates its parsers.
set(LIBCHDR_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libchdr"
    CACHE PATH "libchdr source tree")
if(NOT EXISTS "${LIBCHDR_SOURCE}/CMakeLists.txt")
  message(FATAL_ERROR "Initialize the submodules with: git submodule update --init --recursive")
endif()
set(BUILD_SHARED_LIBS OFF)
set(CHDR_WANT_TESTS OFF)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
add_subdirectory("${LIBCHDR_SOURCE}" chdr EXCLUDE_FROM_ALL)
set(formats ccd cdi chd cue iso mds nrg)
file(READ "${MIRAGE_SOURCE}/mirage/mirage.c" mirage_core)
set(declarations "")
set(registrations "")
foreach(format IN LISTS formats)
  string(APPEND declarations "GType mirage_parser_${format}_get_type(void);\n")
  string(APPEND registrations "    g_type_ensure(mirage_parser_${format}_get_type());\n")
endforeach()
string(FIND "${mirage_core}" "    /* *** Load plugins *** */" begin)
string(FIND "${mirage_core}" "    /* *** Get parsers and filter streams *** */" end)
if(begin LESS 0 OR end LESS begin)
  message(FATAL_ERROR "Unexpected libmirage module loader")
endif()
string(SUBSTRING "${mirage_core}" 0 ${begin} core_prefix)
string(SUBSTRING "${mirage_core}" ${end} -1 core_suffix)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/mirage-core.c"
  "#include <glib-object.h>\n${declarations}${core_prefix}${registrations}${core_suffix}")
file(GLOB mirage_sources CONFIGURE_DEPENDS "${MIRAGE_SOURCE}/mirage/*.c")
list(REMOVE_ITEM mirage_sources "${MIRAGE_SOURCE}/mirage/mirage.c")
add_library(mirage STATIC ${mirage_sources} "${CMAKE_CURRENT_BINARY_DIR}/mirage-core.c")
target_include_directories(mirage PUBLIC "${MIRAGE_SOURCE}" "${CMAKE_CURRENT_BINARY_DIR}"
  PRIVATE src "${MIRAGE_SOURCE}/mirage")
target_include_directories(mirage SYSTEM PUBLIC ${GLIB_STATIC_INCLUDE_DIRS})
target_compile_definitions(mirage PUBLIC GLIB_STATIC_COMPILATION GOBJECT_STATIC_COMPILATION
  GIO_STATIC_COMPILATION GMODULE_STATIC_COMPILATION)
target_link_directories(mirage PUBLIC ${GLIB_STATIC_LIBRARY_DIRS})
target_link_libraries(mirage PUBLIC ${GLIB_STATIC_LIBRARIES} iconv)
target_include_directories(mirage PRIVATE "${LIBCHDR_SOURCE}/include/libchdr")
target_compile_definitions(mirage PRIVATE HAVE_NEW_IO_API)
target_link_libraries(mirage PRIVATE chdr-static)
target_sources(mirage PRIVATE "${MIRAGE_SOURCE}/images/image-chd/fragment.c")
foreach(format IN LISTS formats)
  set(parser_dir "${MIRAGE_SOURCE}/images/image-${format}")
  file(READ "${parser_dir}/parser.c" parser)
  string(REPLACE "G_DEFINE_DYNAMIC_TYPE_EXTENDED(" "G_DEFINE_TYPE_EXTENDED(" parser "${parser}")
  string(REPLACE "G_ADD_PRIVATE_DYNAMIC(" "G_ADD_PRIVATE(" parser "${parser}")
  string(REPLACE "mirage_parser_${format}_register_type(type_module);"
    "(void)type_module;\n    g_type_ensure(mirage_parser_${format}_get_type());" parser "${parser}")
  if(format STREQUAL "chd")
    string(REPLACE "    gint num_sectors;" "    gint num_sectors;\n    gint gd_padding = 0;" parser "${parser}")
    string(REPLACE "    } else /*if (CDROM_TRACK_METADATA2_TAG)*/ {"
      "    } else if (metadata_tag == GDROM_TRACK_METADATA_TAG || metadata_tag == GDROM_OLD_METADATA_TAG) {
        ret = sscanf(metadata_buffer, GDROM_TRACK_METADATA_FORMAT, &track_number, track_mode_str,
                     subchannel_str, &num_sectors, &gd_padding, &pregap_length, pregap_mode_str,
                     pregap_subchannel_str, &postgap_length);
        expected_ret = 9;
    } else {" parser "${parser}")
    string(REPLACE "    track_info->track_number = track_number;"
      "    if (gd_padding < 0 || gd_padding >= num_sectors) {
        g_set_error_literal(error, MIRAGE_ERROR, MIRAGE_ERROR_PARSER_ERROR, \"Invalid GD-ROM track length\");
        return FALSE;
    }
    track_info->track_number = track_number;" parser "${parser}")
    string(REPLACE "    track_info->length = num_sectors;" "    track_info->length = num_sectors;\n    track_info->gd_padding = gd_padding;" parser "${parser}")
    string(REPLACE "struct track_info_t\n{"
      "struct track_info_t\n{\n    gint gd_padding;" parser "${parser}")
    string(REPLACE "        mirage_session_add_track_by_index(session, -1, track);\n        g_object_unref(track);\n\n        /* Update offset"
      "        g_object_set_data(G_OBJECT(track), \"axcdi-end-padding\", GINT_TO_POINTER(track_info.gd_padding + track_info.postgap_length));
        mirage_session_add_track_by_index(session, -1, track);
        g_object_unref(track);

        /* Update offset" parser "${parser}")
    string(REPLACE "            case DVD_METADATA_TAG: {" "            case GDROM_TRACK_METADATA_TAG:\n            case GDROM_OLD_METADATA_TAG:\n            case DVD_METADATA_TAG: {" parser "${parser}")
    string(REPLACE "    if (self->priv->metadata_tag == DVD_METADATA_TAG) {" "    if (self->priv->metadata_tag == GDROM_TRACK_METADATA_TAG || self->priv->metadata_tag == GDROM_OLD_METADATA_TAG)
        g_object_set_data(G_OBJECT(self->priv->disc), \"axcdi-gdrom\", GINT_TO_POINTER(1));
    if (self->priv->metadata_tag == DVD_METADATA_TAG) {" parser "${parser}")
    string(REPLACE "    if (!mirage_parser_chd_parse_subchannel_string(subchannel_str,"
      "    if (metadata_tag == GDROM_OLD_METADATA_TAG && track_info->sector_type == MIRAGE_SECTOR_AUDIO)
        track_info->main_data_format = MIRAGE_MAIN_DATA_FORMAT_AUDIO;
    if (!mirage_parser_chd_parse_subchannel_string(subchannel_str," parser "${parser}")
  endif()
  set(generated "${CMAKE_CURRENT_BINARY_DIR}/parser-${format}.c")
  file(WRITE "${generated}" "${parser}")
  set_source_files_properties("${generated}" PROPERTIES INCLUDE_DIRECTORIES "${parser_dir}")
  target_sources(mirage PRIVATE "${generated}")
endforeach()
add_library(axcdi SHARED src/axcdi.cpp src/discarchive.cpp src/gdi.cpp src/gio-static.c)
target_link_libraries(axcdi PRIVATE mirage)
target_compile_definitions(axcdi PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_options(axcdi PRIVATE -static -Wl,--exclude-all-symbols
  -Wl,--wrap=gio_win32_appinfo_init)
set_target_properties(axcdi PROPERTIES PREFIX "" SUFFIX ".sph")
