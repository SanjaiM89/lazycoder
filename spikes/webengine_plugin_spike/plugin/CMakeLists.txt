add_library(lazycoder_browser_spike MODULE
  plugin.cpp
  spike_interface.h
  browser_spike.json
)
set_target_properties(lazycoder_browser_spike PROPERTIES
  PREFIX ""
  OUTPUT_NAME "lazycoder_browser_spike"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out"
  SKIP_BUILD_RPATH TRUE
)
target_link_libraries(lazycoder_browser_spike PRIVATE
  Qt6::Widgets
  Qt6::WebEngineWidgets
)
# Old-style DT_RPATH so transitive deps (WebChannel, Positioning) resolve from
# the download folder's lib/ too, and no system WebEngine install is needed.
target_link_options(lazycoder_browser_spike PRIVATE
  "-Wl,--disable-new-dtags,-rpath,$ORIGIN/lib"
)
target_compile_definitions(lazycoder_browser_spike PRIVATE
  QT_NO_CAST_FROM_ASCII QT_NO_CAST_TO_ASCII
)
