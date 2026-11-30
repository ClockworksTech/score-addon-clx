#pragma once
#include "Settings.hpp"

#include <ossia/network/base/protocol.hpp>
#include <ossia/network/context_functions.hpp>

#include <memory>
#include <string>
#include <vector>

namespace Clx
{
struct Receiver;

class Protocol final : public ossia::net::protocol_base
{
public:
  Protocol(const ossia::net::network_context_ptr& ctx, const SpecificSettings& s);
  ~Protocol() override;

  void set_device(ossia::net::device_base& dev) override;
  void stop() override;

  bool pull(ossia::net::parameter_base&) override { return false; }
  bool push(const ossia::net::parameter_base&, const ossia::value&) override
  {
    return false;
  }
  bool push_raw(const ossia::net::full_parameter_data&) override { return false; }
  bool observe(ossia::net::parameter_base&, bool) override { return false; }
  bool update(ossia::net::node_base&) override { return false; }

private:
  ossia::net::network_context_ptr m_ctx;
  SpecificSettings m_settings;
  std::shared_ptr<Receiver> m_receiver;
};
}
