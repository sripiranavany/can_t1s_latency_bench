# Zephyr module wrapper for COVESA Open1722, which has no zephyr/module.yml.
#
# The source is not part of this repo. `west update` puts it in deps/open1722;
# without a west workspace, clone it there (see west.yml for the revision).
# Use another copy with -DOPEN1722_DIR=<path>.

if(CONFIG_OPEN1722)
  set(OPEN1722_DIR ${CMAKE_CURRENT_LIST_DIR}/../../deps/open1722
      CACHE PATH "Open1722 source directory")

  if(NOT EXISTS ${OPEN1722_DIR}/include/avtp/acf/Can.h)
    message(FATAL_ERROR
      "Open1722 not found in ${OPEN1722_DIR}. Run `west update`, or clone it "
      "as described in firmware/can_t1s_bridge/README.md.")
  endif()

  zephyr_include_directories(${OPEN1722_DIR}/include)
endif()
