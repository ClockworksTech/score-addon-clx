#include "Protocol.hpp"

#include "MsgPack.hpp"

#include <ossia/detail/logger.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/context.hpp>

#include <boost/asio/ip/multicast.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>

#include <QCryptographicHash>
#include <QNetworkInterface>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <map>
#include <mutex>

namespace Clx
{
using udp = boost::asio::ip::udp;
using clk = std::chrono::steady_clock;
using param = ossia::net::parameter_base;

namespace
{
constexpr uint16_t command_port = 7000;
constexpr std::size_t max_payload = 64 * 1024 * 1024;
constexpr std::size_t max_beats = 20000;

struct Marker
{
  float bpm{}, position{};
  uint32_t beats_to_next{};
};

struct Track
{
  std::vector<Marker> markers;
  uint32_t total_beats{};
  bool has_grid{}, has_cues{}, has_waveform{};
  ossia::value cues, waveform;
  clk::time_point used;
};

struct Transfer
{
  uint64_t total{};
  uint32_t expected{}, max_order{};
  uint64_t received{};
  clk::time_point started;
  std::map<uint32_t, std::string> fragments;
};

struct DeckNodes
{
  param *position{}, *normalized_position{}, *beats{}, *bars{}, *beat_in_bar{},
      *bpm{}, *pitch{}, *length{}, *state{}, *eq{}, *upfader{}, *title{}, *artist{},
      *album{}, *beatgrid{}, *cues{}, *waveform{};
};

struct DeckState
{
  bool has_meta{};
  std::string title, file_path, hash;
  boost::asio::ip::address source;
  float length{}, grid_length{-1.f};
  int waveform_requests{};
  clk::time_point next_request;
};

std::string normalize_hash(std::string h)
{
  while(!h.empty() && (h.back() == 0 || h.back() == ' '))
    h.pop_back();
  if(h.size() != 32)
    return {};
  for(char& c : h)
  {
    if(c >= 'A' && c <= 'F')
      c += 'a' - 'A';
    else if(!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
      return {};
  }
  return h;
}

std::string title_hash(const std::string& title)
{
  if(title.empty())
    return {};
  return QCryptographicHash::hash(
             QByteArray::fromStdString(title), QCryptographicHash::Md5)
      .toHex()
      .toStdString();
}

void set(param* p, ossia::value v)
{
  if(p && p->value() != v)
    p->push_value(std::move(v));
}

ossia::value read_value(MsgPack& r)
{
  uint8_t t = r.peek();
  if((t >= 0xa0 && t <= 0xbf) || (t >= 0xd9 && t <= 0xdb))
    return r.str();
  if(t == 0xc2 || t == 0xc3)
    return r.number() != 0;
  if(int64_t n = r.array(); n >= 0)
  {
    std::vector<ossia::value> list;
    for(int64_t i = 0; i < n && !r.failed; i++)
      list.push_back(read_value(r));
    return list;
  }
  return float(r.number());
}

ossia::value expand_beats(const Track& t, float length)
{
  std::vector<ossia::value> beats;
  const auto& m = t.markers;
  for(std::size_t i = 0; i < m.size() && beats.size() < max_beats; i++)
  {
    beats.push_back(m[i].position);
    float spacing = 0;
    int64_t count = 0;
    if(i + 1 < m.size())
    {
      int64_t n = std::max<uint32_t>(1, m[i].beats_to_next);
      if(m[i + 1].position > m[i].position)
      {
        spacing = (m[i + 1].position - m[i].position) / n;
        count = n;
      }
    }
    else if(m[i].bpm > 0)
    {
      spacing = 60.f / m[i].bpm;
      count = length > 0 ? int64_t((length - m[i].position) / spacing) + 1
                         : int64_t(t.total_beats);
    }
    for(int64_t b = 1; b < count && beats.size() < max_beats; b++)
    {
      float time = m[i].position + b * spacing;
      if(length > 0 && time > length)
        break;
      beats.push_back(time);
    }
  }
  return beats;
}

bool parse_waveform(std::string_view d, ossia::value& out)
{
  auto i32 = [&](std::size_t o) {
    int32_t v;
    std::memcpy(&v, d.data() + o, 4);
    return v;
  };
  if(d.size() < 24)
    return false;
  const int32_t channels = i32(4), bits = i32(16), length = i32(20);
  if(channels <= 0 || channels > 64 || bits != 8 || length <= 0
     || int64_t(length) * channels * 2 > int64_t(d.size() - 24))
    return false;

  std::vector<ossia::value> peaks;
  peaks.reserve(length);
  auto s = reinterpret_cast<const int8_t*>(d.data() + 24);
  for(int32_t px = 0; px < length; px++)
  {
    int peak = 0;
    for(int32_t c = 0; c < 2 * channels; c++)
      peak = std::max(peak, std::abs(int(s[px * 2 * channels + c])));
    peaks.push_back(std::min(1.f, peak / 128.f));
  }
  out = std::move(peaks);
  return true;
}
}

struct Receiver : std::enable_shared_from_this<Receiver>
{
  Receiver(boost::asio::io_context& ctx, const SpecificSettings& s)
      : strand{boost::asio::make_strand(ctx)}
      , sock{strand}
      , sender_sock{strand}
      , timer{strand}
      , settings{s}
  {
  }

  boost::asio::strand<boost::asio::io_context::executor_type> strand;
  udp::socket sock, sender_sock;
  boost::asio::steady_timer timer;
  SpecificSettings settings;

  std::mutex mutex;
  bool stopped{};

  std::vector<DeckNodes> decks;
  std::vector<DeckState> state;
  param *crossfader{}, *active{}, *app_state{};
  param *live_deck{}, *leader_position{}, *project{};
  param *event_name{}, *event_deck{}, *event_values{};

  std::map<std::string, Track> tracks;
  std::map<std::string, Transfer> transfers;
  std::string last_event;
  clk::time_point last_event_at, next_join;

  std::array<char, 65536> buffer;
  udp::endpoint from;

  void build(ossia::net::node_base& root)
  {
    using vt = ossia::val_type;
    auto make = [&](std::string path, vt t) {
      auto p = ossia::net::find_or_create_node(root, path).create_parameter(t);
      p->set_access(ossia::access_mode::GET);
      return p;
    };

    for(int i = 1; i <= settings.decks; i++)
    {
      const std::string d = "/deck/" + std::to_string(i) + "/";
      DeckNodes n;
      n.title = make(d + "title", vt::STRING);
      n.artist = make(d + "artist", vt::STRING);
      n.album = make(d + "album", vt::STRING);
      n.position = make(d + "position", vt::FLOAT);
      n.normalized_position = make(d + "normalized_position", vt::FLOAT);
      n.length = make(d + "length", vt::FLOAT);
      n.bpm = make(d + "bpm", vt::FLOAT);
      n.pitch = make(d + "pitch", vt::FLOAT);
      n.beats = make(d + "beats", vt::FLOAT);
      n.bars = make(d + "bars", vt::FLOAT);
      n.beat_in_bar = make(d + "beat_in_bar", vt::INT);
      n.state = make(d + "state", vt::INT);
      n.eq = make(d + "eq", vt::VEC3F);
      n.upfader = make(d + "upfader", vt::FLOAT);
      n.beatgrid = make(d + "beatgrid", vt::LIST);
      n.cues = make(d + "cues", vt::LIST);
      if(settings.waveforms)
        n.waveform = make(d + "waveform", vt::LIST);
      decks.push_back(n);
    }
    state.resize(decks.size());

    crossfader = make("/mixer/crossfader", vt::FLOAT);
    active = make("/mixer/active", vt::INT);
    app_state = make("/mixer/app_state", vt::STRING);
    live_deck = make("/leader/live_deck", vt::INT);
    leader_position = make("/leader/position", vt::FLOAT);
    project = make("/leader/project", vt::STRING);
    event_name = make("/event/name", vt::STRING);
    event_deck = make("/event/deck", vt::INT);
    event_values = make("/event/values", vt::LIST);
  }

  void open()
  {
    using namespace boost::asio;
    sock.open(udp::v4());
    sock.set_option(socket_base::reuse_address(true));
#if defined(SO_REUSEPORT)
    sock.set_option(detail::socket_option::boolean<SOL_SOCKET, SO_REUSEPORT>(true));
#endif
    sock.set_option(socket_base::receive_buffer_size(2 * 1024 * 1024));
    sock.bind({ip::address_v4::any(), uint16_t(settings.port)});

    if(settings.multicast)
    {
      boost::system::error_code ec;
      auto group = ip::make_address_v4(settings.group.toStdString(), ec);
      bool joined = false;
      for(const auto& a : QNetworkInterface::allAddresses())
      {
        if(ec || a.protocol() != QAbstractSocket::IPv4Protocol)
          continue;
        boost::system::error_code jec;
        sock.set_option(
            ip::multicast::join_group(group, ip::address_v4(a.toIPv4Address())), jec);
        joined |= !jec;
      }
      if(!ec && !joined)
        sock.set_option(ip::multicast::join_group(group), ec);
      if(ec)
        ossia::logger().warn("CLX: couldn't join {}: {}", settings.group.toStdString(), ec.message());
    }

    sender_sock.open(udp::v4());
    sender_sock.set_option(socket_base::broadcast(true));

    post(strand, [self = shared_from_this()] {
      self->receive();
      self->tick();
    });
  }

  void stop()
  {
    {
      std::lock_guard l{mutex};
      if(stopped)
        return;
      stopped = true;
    }
    boost::asio::post(strand, [self = shared_from_this()] {
      boost::system::error_code ec;
      self->timer.cancel();
      self->sock.close(ec);
      self->sender_sock.close(ec);
    });
  }

  void receive()
  {
    sock.async_receive_from(
        boost::asio::buffer(buffer), from,
        [self = shared_from_this()](boost::system::error_code ec, std::size_t n) {
      if(ec == boost::asio::error::operation_aborted)
        return;
      {
        std::lock_guard l{self->mutex};
        if(self->stopped)
          return;
        if(!ec)
          self->handle(self->buffer.data(), n, self->from.address());
      }
      self->receive();
    });
  }

  void send(std::initializer_list<uint8_t> bytes, const boost::asio::ip::address& a, uint16_t port)
  {
    boost::system::error_code ec;
    std::array<uint8_t, 2> data{};
    std::copy(bytes.begin(), bytes.end(), data.begin());
    sender_sock.send_to(boost::asio::buffer(data.data(), bytes.size()), {a, port}, 0, ec);
  }

  void tick()
  {
    {
      std::lock_guard l{mutex};
      if(stopped)
        return;
      const auto now = clk::now();
      if(now >= next_join)
      {
        next_join = now + std::chrono::seconds(5);
        // A limited broadcast never reaches a sender on the same Mac.
        send({0x09}, boost::asio::ip::address_v4::broadcast(), command_port);
        send({0x09}, boost::asio::ip::address_v4::loopback(), command_port);
      }
      for(std::size_t i = 0; i < state.size(); i++)
      {
        auto& s = state[i];
        if(!settings.waveforms || s.hash.empty() || s.source.is_unspecified()
           || s.waveform_requests >= 5 || now < s.next_request)
          continue;
        if(auto t = tracks.find(s.hash); t != tracks.end() && t->second.has_waveform)
          continue;
        s.waveform_requests++;
        s.next_request = now + std::chrono::seconds(5);
        send({0x03, uint8_t(i + 1)}, s.source, command_port);
        send({0x03, uint8_t(i + 1)}, s.source, uint16_t(settings.port));
      }
    }
    timer.expires_after(std::chrono::seconds(1));
    timer.async_wait([self = shared_from_this()](boost::system::error_code ec) {
      if(!ec)
        self->tick();
    });
  }

  int deck_index(double deck) const
  {
    int i = int(deck) - 1;
    return i >= 0 && i < int(decks.size()) ? i : -1;
  }

  void handle(const char* data, std::size_t n, const boost::asio::ip::address& source)
  {
    if(n < 2)
      return;
    MsgPack r{data + 1, n - 1};
    switch(uint8_t(data[0]))
    {
      case 0x00: control(r); break;
      case 0x01: deck(r, source); break;
      case 0x02: meta(r, source); break;
      case 0x04: event(r, std::string_view{data, n}); break;
      case 0x05: binary(r, source); break;
    }
  }

  void deck(MsgPack& r, const boost::asio::ip::address& source)
  {
    double v[7]{};
    float eq[3]{};
    double deck = 0, beat = 0, st = 0;
    for(int64_t i = 0, n = r.map(); i < n && !r.failed; i++)
    {
      auto k = r.raw();
      if(k == "Pitch") v[0] = r.number();
      else if(k == "Position") v[1] = r.number();
      else if(k == "Position2") v[2] = r.number();
      else if(k == "NormalizedPosition") v[3] = r.number();
      else if(k == "BPM") v[4] = r.number();
      else if(k == "Length") v[5] = r.number();
      else if(k == "EQLow") eq[0] = r.number();
      else if(k == "EQMid") eq[1] = r.number();
      else if(k == "EQHigh") eq[2] = r.number();
      else if(k == "Deck") deck = r.number();
      else if(k == "Beat") beat = r.number();
      else if(k == "State") st = r.number();
      else r.skip();
    }
    int i = deck_index(deck);
    if(r.failed || i < 0)
      return;
    auto& d = decks[i];
    auto& s = state[i];
    s.source = source;
    set(d.pitch, float(v[0]));
    set(d.position, float(v[1]));
    set(d.beats, float(v[2] * 4.));
    set(d.bars, float(v[2]));
    set(d.normalized_position, float(v[3]));
    set(d.bpm, float(v[4]));
    set(d.length, float(v[5]));
    set(d.beat_in_bar, beat >= 1 && beat <= 4 ? int(beat) : 0);
    set(d.state, int(st));
    set(d.eq, ossia::vec3f{eq[0], eq[1], eq[2]});

    s.length = float(v[5]);
    if(auto t = tracks.find(s.hash);
       t != tracks.end() && t->second.has_grid && std::abs(s.length - s.grid_length) > 0.01f)
      publish(i);
  }

  void meta(MsgPack& r, const boost::asio::ip::address& source)
  {
    double deck = 0;
    std::string title, artist, album, path;
    for(int64_t i = 0, n = r.map(); i < n && !r.failed; i++)
    {
      auto k = r.raw();
      if(k == "Deck") deck = r.number();
      else if(k == "Title") title = r.str();
      else if(k == "Artist") artist = r.str();
      else if(k == "Album") album = r.str();
      else if(k == "FilePath") path = r.str();
      else r.skip();
    }
    int i = deck_index(deck);
    if(r.failed || i < 0)
      return;
    auto& s = state[i];
    s.source = source;
    set(decks[i].title, title);
    set(decks[i].artist, artist);
    set(decks[i].album, album);
    if(s.has_meta && s.title == title && s.file_path == path)
      return;
    s.has_meta = true;
    s.title = title;
    s.file_path = path;
    s.hash = title_hash(title);
    s.waveform_requests = 0;
    s.next_request = clk::now();
    publish(i);
  }

  void control(MsgPack& r)
  {
    static constexpr std::string_view upfaders[] = {
        "UpfaderA", "UpfaderB", "UpfaderC", "UpfaderD", "UpfaderE", "UpfaderF"};
    for(int64_t i = 0, n = r.map(); i < n && !r.failed; i++)
    {
      auto k = r.raw();
      auto u = std::find(std::begin(upfaders), std::end(upfaders), k);
      if(u != std::end(upfaders))
      {
        float v = r.number();
        if(std::size_t d = u - std::begin(upfaders); d < decks.size())
          set(decks[d].upfader, v);
      }
      else if(k == "Crossfader") set(crossfader, float(r.number()));
      else if(k == "Active" || k == "SeratoActive") set(active, int(r.number()));
      else if(k == "AppState") set(app_state, r.str());
      else r.skip();
    }
  }

  void event(MsgPack& r, std::string_view bytes)
  {
    const auto now = clk::now();
    if(bytes == last_event && now - last_event_at < std::chrono::milliseconds(20))
      return;
    last_event = bytes;
    last_event_at = now;

    std::string name;
    double deck = 0;
    ossia::value values = std::vector<ossia::value>{};
    for(int64_t i = 0, n = r.map(); i < n && !r.failed; i++)
    {
      auto k = r.raw();
      if(k == "Event") name = r.str();
      else if(k == "Deck") deck = r.number();
      else if(k == "Values")
      {
        if(auto v = read_value(r); v.get_type() == ossia::val_type::LIST)
          values = std::move(v);
      }
      else if(k == "Value") values = std::vector<ossia::value>{float(r.number())};
      else r.skip();
    }
    if(r.failed)
      return;
    event_values->push_value(values);
    event_deck->push_value(int(deck));
    event_name->push_value(name);
  }

  void binary(MsgPack& r, const boost::asio::ip::address& source)
  {
    std::string type, hash;
    std::string_view data;
    uint64_t total = 0;
    uint32_t order = 0, count = 0;
    for(int64_t i = 0, n = r.map(); i < n && !r.failed; i++)
    {
      auto k = r.raw();
      if(k == "Type") type = r.str();
      else if(k == "Hash") hash = r.bytes();
      else if(k == "Total") total = r.number();
      else if(k == "Order") order = r.number();
      else if(k == "TotalPackets") count = r.number();
      else if(k == "Data") data = r.raw();
      else r.skip();
    }
    if(r.failed)
      return;

    if(type == "leader")
      return leader(data);
    if(type != "waveform" && type != "beatgrid" && type != "cues")
      return;
    if(type == "waveform" && !settings.waveforms)
      return;

    std::string payload;
    if(reassemble(source.to_string() + "/" + type + "/" + hash, total, order, count, data, payload))
    {
      MsgPack p{payload.data(), payload.size()};
      if(type == "beatgrid") beatgrid(p);
      else if(type == "cues") cues(p);
      else waveform(p);
    }
  }

  bool reassemble(
      const std::string& key, uint64_t total, uint32_t order, uint32_t count,
      std::string_view data, std::string& out)
  {
    const auto now = clk::now();
    std::erase_if(transfers, [&](const auto& t) {
      return now - t.second.started > std::chrono::seconds(30);
    });
    if(total > max_payload || (count != 0 && order >= count))
      return false;

    auto& t = transfers[key];
    auto stored = t.fragments.find(order);
    if(t.fragments.empty() || t.total != total || (count && t.expected && count != t.expected)
       || (stored != t.fragments.end() && stored->second != data))
      t = Transfer{total, count, 0, 0, now, {}};
    if(!t.expected)
      t.expected = count;
    if(t.fragments.emplace(order, std::string{data}).second)
    {
      t.received += data.size();
      t.max_order = std::max(t.max_order, order);
    }
    if(t.received > max_payload)
      return transfers.erase(key), false;

    const bool complete = t.expected ? t.fragments.size() == t.expected
                                     : t.received == t.total
                                           && t.fragments.size() == t.max_order + 1ull;
    if(!complete)
      return false;
    for(auto& [o, f] : t.fragments)
      out += f;
    transfers.erase(key);
    return true;
  }

  void leader(std::string_view data)
  {
    MsgPack r{data.data(), data.size()};
    for(int64_t i = 0, n = r.map(); i < n && !r.failed; i++)
    {
      auto k = r.raw();
      if(k == "LiveDeck") set(live_deck, int(r.number()));
      else if(k == "Position") set(leader_position, float(r.number()));
      else if(k == "Project") set(project, r.str());
      else r.skip();
    }
  }

  Track& track(const std::string& hash)
  {
    if(!tracks.contains(hash) && tracks.size() >= 32)
    {
      auto oldest = tracks.end();
      for(auto it = tracks.begin(); it != tracks.end(); ++it)
      {
        bool loaded = std::any_of(
            state.begin(), state.end(), [&](auto& s) { return s.hash == it->first; });
        if(!loaded && (oldest == tracks.end() || it->second.used < oldest->second.used))
          oldest = it;
      }
      if(oldest != tracks.end())
        tracks.erase(oldest);
    }
    auto& t = tracks[hash];
    t.used = clk::now();
    return t;
  }

  void beatgrid(MsgPack& r)
  {
    std::string hash;
    Track grid;
    for(int64_t i = 0, n = r.map(); i < n && !r.failed; i++)
    {
      auto k = r.raw();
      if(k == "Hash") hash = normalize_hash(r.bytes());
      else if(k == "Total") grid.total_beats = r.number();
      else if(k == "Markers" && r.peek() != 0xc0)
      {
        for(int64_t m = 0, count = r.array(); m < count && !r.failed; m++)
        {
          Marker mk;
          for(int64_t j = 0, f = r.map(); j < f && !r.failed; j++)
          {
            auto mkey = r.raw();
            if(mkey == "Bpm") mk.bpm = r.number();
            else if(mkey == "Position") mk.position = r.number();
            else if(mkey == "BeatsToNext") mk.beats_to_next = r.number();
            else r.skip();
          }
          grid.markers.push_back(mk);
        }
      }
      else r.skip();
    }
    if(r.failed || hash.empty())
      return;
    auto& t = track(hash);
    t.markers = std::move(grid.markers);
    t.total_beats = grid.total_beats;
    t.has_grid = true;
    publish_hash(hash);
  }

  void cues(MsgPack& r)
  {
    std::string hash;
    std::vector<ossia::value> times;
    for(int64_t i = 0, n = r.map(); i < n && !r.failed; i++)
    {
      auto k = r.raw();
      if(k == "Hash") hash = normalize_hash(r.bytes());
      else if(k == "Cues" && r.peek() != 0xc0)
      {
        for(int64_t c = 0, count = r.array(); c < count && !r.failed; c++)
        {
          float time = 0;
          for(int64_t j = 0, f = r.map(); j < f && !r.failed; j++)
          {
            if(r.raw() == "Time") time = r.number();
            else r.skip();
          }
          times.push_back(time);
        }
      }
      else r.skip();
    }
    if(r.failed || hash.empty())
      return;
    auto& t = track(hash);
    t.cues = std::move(times);
    t.has_cues = true;
    publish_hash(hash);
  }

  void waveform(MsgPack& r)
  {
    std::string hash;
    std::string_view data;
    bool replace = false;
    for(int64_t i = 0, n = r.map(); i < n && !r.failed; i++)
    {
      auto k = r.raw();
      if(k == "Hash") hash = normalize_hash(r.bytes());
      else if(k == "Data") data = r.raw();
      else if(k == "Replace") replace = r.number() != 0;
      else r.skip();
    }
    if(r.failed || hash.empty())
      return;
    auto& t = track(hash);
    if(t.has_waveform && !replace)
      return;
    if(parse_waveform(data, t.waveform))
    {
      t.has_waveform = true;
      publish_hash(hash);
    }
  }

  void publish_hash(const std::string& hash)
  {
    for(std::size_t i = 0; i < state.size(); i++)
      if(state[i].hash == hash)
        publish(i);
  }

  void publish(std::size_t i)
  {
    auto& d = decks[i];
    auto& s = state[i];
    const ossia::value empty = std::vector<ossia::value>{};
    auto it = tracks.find(s.hash);
    Track* t = it != tracks.end() ? &it->second : nullptr;
    s.grid_length = t && t->has_grid ? s.length : -1.f;
    set(d.beatgrid, t && t->has_grid ? expand_beats(*t, s.length) : empty);
    set(d.cues, t && t->has_cues ? t->cues : empty);
    set(d.waveform, t && t->has_waveform ? t->waveform : empty);
  }
};

Protocol::Protocol(const ossia::net::network_context_ptr& ctx, const SpecificSettings& s)
    : protocol_base{flags{}}
    , m_ctx{ctx}
    , m_settings{s}
    , m_receiver{std::make_shared<Receiver>(ctx->context, s)}
{
}

Protocol::~Protocol()
{
  stop();
}

void Protocol::set_device(ossia::net::device_base& dev)
{
  m_receiver->build(dev.get_root_node());
  try
  {
    m_receiver->open();
  }
  catch(const std::exception& e)
  {
    ossia::logger().error("CLX: couldn't listen on port {}: {}", m_settings.port, e.what());
  }
}

void Protocol::stop()
{
  m_receiver->stop();
}
}
