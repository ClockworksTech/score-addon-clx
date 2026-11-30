#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace Clx
{
// Just enough MessagePack to read CLX packets. Errors set `failed` and read as 0.
struct MsgPack
{
  const uint8_t* p{};
  const uint8_t* end{};
  bool failed{};

  MsgPack(const void* data, std::size_t size)
      : p{static_cast<const uint8_t*>(data)}
      , end{p + size}
  {
  }

  bool need(std::size_t n)
  {
    if(failed || std::size_t(end - p) < n)
      failed = true;
    return !failed;
  }

  uint8_t peek() { return need(1) ? *p : 0; }

  uint64_t be(int n)
  {
    if(!need(n))
      return 0;
    uint64_t v = 0;
    for(int i = 0; i < n; i++)
      v = (v << 8) | p[i];
    p += n;
    return v;
  }

  int64_t header(uint8_t fix_lo, uint8_t fix_hi, uint8_t fix_mask, uint8_t b16, uint8_t b32)
  {
    uint8_t t = peek();
    if(failed)
      return -1;
    if(t >= fix_lo && t <= fix_hi)
      return p++, t & fix_mask;
    if(t == b16)
      return p++, int64_t(be(2));
    if(t == b32)
      return p++, int64_t(be(4));
    return -1;
  }

  int64_t map() { return header(0x80, 0x8f, 0x0f, 0xde, 0xdf); }
  int64_t array() { return header(0x90, 0x9f, 0x0f, 0xdc, 0xdd); }

  std::string_view raw()
  {
    uint8_t t = peek();
    if(failed)
      return {};
    std::size_t n = 0;
    if(t >= 0xa0 && t <= 0xbf)
      p++, n = t & 0x1f;
    else if(t == 0xd9 || t == 0xc4)
      p++, n = be(1);
    else if(t == 0xda || t == 0xc5)
      p++, n = be(2);
    else if(t == 0xdb || t == 0xc6)
      p++, n = be(4);
    else
    {
      skip();
      return {};
    }
    if(!need(n))
      return {};
    std::string_view s{reinterpret_cast<const char*>(p), n};
    p += n;
    return s;
  }

  std::string str() { return std::string{raw()}; }

  // Bytes, also accepting an array of ints (the Viewer's envelope hash).
  std::string bytes()
  {
    if(int64_t n = array(); n >= 0)
    {
      std::string s;
      for(int64_t i = 0; i < n && !failed; i++)
        s.push_back(char(number()));
      return s;
    }
    return str();
  }

  double number()
  {
    uint8_t t = peek();
    if(failed)
      return 0;
    if(t <= 0x7f)
      return p++, t;
    if(t >= 0xe0)
      return p++, int8_t(t);
    p++;
    switch(t)
    {
      case 0xc0: return 0;
      case 0xc2: return 0;
      case 0xc3: return 1;
      case 0xcc: return double(be(1));
      case 0xcd: return double(be(2));
      case 0xce: return double(be(4));
      case 0xcf: return double(be(8));
      case 0xd0: return double(int8_t(be(1)));
      case 0xd1: return double(int16_t(be(2)));
      case 0xd2: return double(int32_t(be(4)));
      case 0xd3: return double(int64_t(be(8)));
      case 0xca: {
        uint32_t u = uint32_t(be(4));
        float f;
        std::memcpy(&f, &u, 4);
        return f;
      }
      case 0xcb: {
        uint64_t u = be(8);
        double d;
        std::memcpy(&d, &u, 8);
        return d;
      }
    }
    p--;
    if(t == 0xc1)
      failed = true;
    else
      skip();
    return 0;
  }

  void skip(int depth = 0)
  {
    uint8_t t = peek();
    if(failed || depth > 32)
    {
      failed = true;
      return;
    }
    if(int64_t n = map(); n >= 0)
    {
      for(int64_t i = 0; i < 2 * n && !failed; i++)
        skip(depth + 1);
      return;
    }
    if(int64_t n = array(); n >= 0)
    {
      for(int64_t i = 0; i < n && !failed; i++)
        skip(depth + 1);
      return;
    }
    if((t >= 0xa0 && t <= 0xbf) || (t >= 0xc4 && t <= 0xc6) || (t >= 0xd9 && t <= 0xdb))
    {
      raw();
      return;
    }
    if(t >= 0xc7 && t <= 0xc9)
    {
      p++;
      std::size_t n = be(t == 0xc7 ? 1 : t == 0xc8 ? 2 : 4);
      need(n + 1) ? void(p += n + 1) : void();
      return;
    }
    if(t >= 0xd4 && t <= 0xd8)
    {
      p++;
      std::size_t n = (std::size_t(1) << (t - 0xd4)) + 1;
      need(n) ? void(p += n) : void();
      return;
    }
    number();
  }
};
}
