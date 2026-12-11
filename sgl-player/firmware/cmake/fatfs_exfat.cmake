# Build with exFAT enabled in this project while keeping the installed SDK intact.
# All FatFs callers must use the same header because exFAT changes FatFs structs.
set(fatfs_sdk "$ENV{IDF_PATH}/components/fatfs")
set(fatfs_component "${CMAKE_BINARY_DIR}/fatfs_components/fatfs")
set(fatfs_header "${fatfs_sdk}/src/ffconf.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${fatfs_header}")

file(READ "${fatfs_header}" fatfs_config)
set(exfat_define "#define[ \t]+FF_FS_EXFAT[ \t]+[01]")
if(NOT fatfs_config MATCHES "${exfat_define}")
    message(FATAL_ERROR "Cannot find FF_FS_EXFAT in ${fatfs_header}")
endif()
string(REGEX REPLACE "${exfat_define}" "#define FF_FS_EXFAT 1" fatfs_config "${fatfs_config}")

# The exFAT directory reader uses FF_USE_LABEL as a C expression. Kconfig
# omits CONFIG_FATFS_USE_LABEL entirely when the option is disabled.
string(REGEX REPLACE "#define[ \t]+FF_USE_LABEL[ \t]+CONFIG_FATFS_USE_LABEL"
    "#ifdef CONFIG_FATFS_USE_LABEL\n#define FF_USE_LABEL CONFIG_FATFS_USE_LABEL\n#else\n#define FF_USE_LABEL 0\n#endif"
    fatfs_config "${fatfs_config}")
file(COPY "${fatfs_sdk}/" DESTINATION "${fatfs_component}" PATTERN "ffconf.h" EXCLUDE)
file(CONFIGURE OUTPUT "${fatfs_component}/src/ffconf.h" CONTENT "${fatfs_config}" @ONLY)
list(APPEND EXTRA_COMPONENT_DIRS "${fatfs_component}")
