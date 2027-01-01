add_executable(browser_spike_host main.cpp)
target_include_directories(browser_spike_host PRIVATE "${CMAKE_SOURCE_DIR}/plugin")
target_link_libraries(browser_spike_host PRIVATE
  Qt6::Core
  Qt6::Gui
  Qt6::Widgets
)
# Deliberately no Qt6::WebEngineWidgets here: the host must not link WebEngine.
