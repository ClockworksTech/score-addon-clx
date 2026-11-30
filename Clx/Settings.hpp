#pragma once
#include <QString>

#include <verdigris>

namespace Clx
{
struct SpecificSettings
{
  int port{3650};
  bool multicast{true};
  QString group{"239.0.0.1"};
  int decks{4};
  bool waveforms{false};
};
}

Q_DECLARE_METATYPE(Clx::SpecificSettings)
W_REGISTER_ARGTYPE(Clx::SpecificSettings)
