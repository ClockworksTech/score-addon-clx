#include "Device.hpp"

#include "Protocol.hpp"
#include "Settings.hpp"

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/network/context.hpp>
#include <ossia/network/generic/generic_device.hpp>

#include <QCheckBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QSpinBox>

template <>
void DataStreamReader::read(const Clx::SpecificSettings& n)
{
  m_stream << n.port << n.multicast << n.group << n.decks << n.waveforms;
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Clx::SpecificSettings& n)
{
  m_stream >> n.port >> n.multicast >> n.group >> n.decks >> n.waveforms;
  checkDelimiter();
}

template <>
void JSONReader::read(const Clx::SpecificSettings& n)
{
  obj["Port"] = n.port;
  obj["Multicast"] = n.multicast;
  obj["Group"] = n.group;
  obj["Decks"] = n.decks;
  obj["Waveforms"] = n.waveforms;
}

template <>
void JSONWriter::write(Clx::SpecificSettings& n)
{
  n.port = obj["Port"].toInt();
  n.multicast = obj["Multicast"].toBool();
  n.group = obj["Group"].toString();
  n.decks = obj["Decks"].toInt();
  n.waveforms = obj["Waveforms"].toBool();
}

namespace Clx
{
Device::Device(
    const ::Device::DeviceSettings& settings, const ossia::net::network_context_ptr& ctx)
    : OwningDeviceInterface{settings}
    , m_ctx{ctx}
{
  m_capas.canRefreshTree = true;
  m_capas.canAddNode = false;
  m_capas.canRemoveNode = false;
  m_capas.canRenameNode = false;
  m_capas.canSetProperties = false;
  m_capas.canSerialize = false;
}

Device::~Device()
{
  disconnect();
}

bool Device::reconnect()
{
  disconnect();
  try
  {
    auto s = settings().deviceSpecificSettings.value<SpecificSettings>();
    m_dev = std::make_unique<ossia::net::generic_device>(
        std::make_unique<Protocol>(m_ctx, s), settings().name.toStdString());
    deviceChanged(nullptr, m_dev.get());
  }
  catch(const std::exception& e)
  {
    qDebug() << "CLX:" << e.what();
  }
  return connected();
}

QString ProtocolFactory::prettyName() const noexcept
{
  return QObject::tr("Clockworks CLX");
}

QString ProtocolFactory::category() const noexcept
{
  return StandardCategories::osc;
}

::Device::DeviceInterface* ProtocolFactory::makeDevice(
    const ::Device::DeviceSettings& settings,
    const Explorer::DeviceDocumentPlugin& plugin, const score::DocumentContext&)
{
  return new Device{settings, plugin.networkContext()};
}

const ::Device::DeviceSettings& ProtocolFactory::defaultSettings() const noexcept
{
  static const ::Device::DeviceSettings s = [&] {
    ::Device::DeviceSettings s;
    s.protocol = concreteKey();
    s.name = "CLX";
    s.deviceSpecificSettings = QVariant::fromValue(SpecificSettings{});
    return s;
  }();
  return s;
}

::Device::ProtocolSettingsWidget* ProtocolFactory::makeSettingsWidget()
{
  return new SettingsWidget;
}

QVariant ProtocolFactory::makeProtocolSpecificSettings(const VisitorVariant& visitor) const
{
  return makeProtocolSpecificSettings_T<SpecificSettings>(visitor);
}

void ProtocolFactory::serializeProtocolSpecificSettings(
    const QVariant& data, const VisitorVariant& visitor) const
{
  serializeProtocolSpecificSettings_T<SpecificSettings>(data, visitor);
}

bool ProtocolFactory::checkCompatibility(
    const ::Device::DeviceSettings& a, const ::Device::DeviceSettings& b) const noexcept
{
  return a.protocol != b.protocol || a.name != b.name;
}

SettingsWidget::SettingsWidget(QWidget* parent)
    : ProtocolSettingsWidget{parent}
    , m_name{new QLineEdit{"CLX", this}}
    , m_port{new QSpinBox{this}}
    , m_multicast{new QCheckBox{this}}
    , m_group{new QLineEdit{"239.0.0.1", this}}
    , m_decks{new QSpinBox{this}}
    , m_waveforms{new QCheckBox{this}}
{
  m_port->setRange(1, 65535);
  m_port->setValue(3650);
  m_multicast->setChecked(true);
  m_decks->setRange(1, 8);
  m_decks->setValue(4);

  auto layout = new QFormLayout{this};
  layout->addRow(tr("Device name"), m_name);
  layout->addRow(tr("Port"), m_port);
  layout->addRow(tr("Multicast"), m_multicast);
  layout->addRow(tr("Multicast group"), m_group);
  layout->addRow(tr("Decks"), m_decks);
  layout->addRow(tr("Request waveforms"), m_waveforms);
}

::Device::DeviceSettings SettingsWidget::getSettings() const
{
  ::Device::DeviceSettings s;
  s.name = m_name->text();
  s.protocol = ProtocolFactory::static_concreteKey();
  SpecificSettings spec;
  spec.port = m_port->value();
  spec.multicast = m_multicast->isChecked();
  spec.group = m_group->text();
  spec.decks = m_decks->value();
  spec.waveforms = m_waveforms->isChecked();
  s.deviceSpecificSettings = QVariant::fromValue(spec);
  return s;
}

void SettingsWidget::setSettings(const ::Device::DeviceSettings& settings)
{
  m_name->setText(settings.name);
  if(settings.deviceSpecificSettings.canConvert<SpecificSettings>())
  {
    auto spec = settings.deviceSpecificSettings.value<SpecificSettings>();
    m_port->setValue(spec.port);
    m_multicast->setChecked(spec.multicast);
    m_group->setText(spec.group);
    m_decks->setValue(spec.decks);
    m_waveforms->setChecked(spec.waveforms);
  }
}
}
