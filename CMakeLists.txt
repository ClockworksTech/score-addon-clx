project(score_addon_clx LANGUAGES CXX)

add_library(score_addon_clx
  score_addon_clx.hpp
  Clx/Settings.hpp
  Clx/MsgPack.hpp
  Clx/Protocol.hpp
  Clx/Device.hpp

  score_addon_clx.cpp
  Clx/Protocol.cpp
  Clx/Device.cpp
)

target_link_libraries(score_addon_clx PUBLIC score_plugin_deviceexplorer ${QT_PREFIX}::Network)

setup_score_plugin(score_addon_clx)
