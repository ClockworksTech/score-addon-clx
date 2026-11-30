#pragma once
#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/ProtocolSettingsWidget.hpp>
#include <Explorer/DefaultProtocolFactory.hpp>

class QCheckBox;
class QLineEdit;
class QSpinBox;

namespace Clx
{
class Device final : public ::Device::OwningDeviceInterface
{
public:
  Device(const ::Device::DeviceSettings& settings, const ossia::net::network_context_ptr& ctx);
  ~Device();

  bool reconnect() override;

private:
  ossia::net::network_context_ptr m_ctx;
};

class ProtocolFactory final : public Protocols::DefaultProtocolFactory
{
  SCORE_CONCRETE("31ed4830-86e3-4214-bf47-cd0d95d0139d")

public:
  QString prettyName() const noexcept override;
  QString category() const noexcept override;
  ::Device::DeviceInterface* makeDevice(
      const ::Device::DeviceSettings& settings,
      const Explorer::DeviceDocumentPlugin& plugin,
      const score::DocumentContext& ctx) override;
  const ::Device::DeviceSettings& defaultSettings() const noexcept override;
  ::Device::ProtocolSettingsWidget* makeSettingsWidget() override;
  QVariant makeProtocolSpecificSettings(const VisitorVariant& visitor) const override;
  void serializeProtocolSpecificSettings(
      const QVariant& data, const VisitorVariant& visitor) const override;
  bool checkCompatibility(
      const ::Device::DeviceSettings& a,
      const ::Device::DeviceSettings& b) const noexcept override;
};

class SettingsWidget final : public ::Device::ProtocolSettingsWidget
{
public:
  explicit SettingsWidget(QWidget* parent = nullptr);
  ::Device::DeviceSettings getSettings() const override;
  void setSettings(const ::Device::DeviceSettings& settings) override;

private:
  QLineEdit* m_name{};
  QSpinBox* m_port{};
  QCheckBox* m_multicast{};
  QLineEdit* m_group{};
  QSpinBox* m_decks{};
  QCheckBox* m_waveforms{};
};
}
