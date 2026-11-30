#include "score_addon_clx.hpp"

#include "Clx/Device.hpp"

#include <score/plugins/FactorySetup.hpp>

score_addon_clx::score_addon_clx() = default;
score_addon_clx::~score_addon_clx() = default;

std::vector<score::InterfaceBase*> score_addon_clx::factories(
    const score::ApplicationContext& ctx, const score::InterfaceKey& key) const
{
  return instantiate_factories<
      score::ApplicationContext, FW<Device::ProtocolFactory, Clx::ProtocolFactory>>(
      ctx, key);
}

#include <score/plugins/PluginInstances.hpp>
SCORE_EXPORT_PLUGIN(score_addon_clx)
