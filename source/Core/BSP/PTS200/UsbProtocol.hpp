#pragma once

#include <charconv>
#include <stdint.h>
#include <string_view>

namespace PTS200::Usb {
inline constexpr std::string_view prefix          = "@PTS200 ";
inline constexpr unsigned         protocolVersion = 1;

enum class Command { Invalid, Info, Status, Settings, Set, HeatTrace, Motion, Screen, Press, Reboot, Bootloader };

struct Request {
  uint32_t         id      = 0;
  Command          command = Command::Invalid;
  uint8_t          buttons = 0;
  bool             hold    = false;
  std::string_view setting;
  uint16_t         value = 0;
};

inline Request parseRequest(std::string_view line) {
  if (line.substr(0, prefix.size()) != prefix) {
    return {};
  }
  line.remove_prefix(prefix.size());
  const auto separator = line.find(' ');
  if (separator == std::string_view::npos) {
    return {};
  }
  Request     request;
  const char *idEnd  = line.data() + separator;
  const auto  parsed = std::from_chars(line.data(), idEnd, request.id);
  if (parsed.ec != std::errc{} || parsed.ptr != idEnd || request.id == 0) {
    return {};
  }
  line.remove_prefix(separator + 1);
  if (!line.empty() && line.back() == '\r') {
    line.remove_suffix(1);
  }
  if (line == "info") {
    request.command = Command::Info;
  } else if (line == "status") {
    request.command = Command::Status;
  } else if (line == "settings") {
    request.command = Command::Settings;
  } else if (line.substr(0, 4) == "set ") {
    line.remove_prefix(4);
    const auto split = line.find(' ');
    if (split != std::string_view::npos) {
      request.setting = line.substr(0, split);
      line.remove_prefix(split + 1);
      const auto value = std::from_chars(line.data(), line.data() + line.size(), request.value);
      if (value.ec == std::errc{} && value.ptr == line.data() + line.size()) {
        request.command = Command::Set;
      }
    }
  } else if (line == "heat-trace") {
    request.command = Command::HeatTrace;

  } else if (line == "motion") {
    request.command = Command::Motion;
  } else if (line == "screen") {
    request.command = Command::Screen;
  } else if (line == "reboot") {
    request.command = Command::Reboot;
  } else if (line == "bootloader") {
    request.command = Command::Bootloader;
  } else if (line.substr(0, 6) == "press ") {
    line.remove_prefix(6);
    const auto duration = line.find(' ');
    const auto button   = line.substr(0, duration);
    if (duration != std::string_view::npos) {
      if (line.substr(duration + 1) != "hold") {
        return request;
      }
      request.hold = true;
    }
    if (button == "plus") {
      request.buttons = 1;
    } else if (button == "minus") {
      request.buttons = 2;
    } else if (button == "center") {
      request.buttons = 3;
    } else {
      return request;
    }
    request.command = Command::Press;
  }
  return request;
}
} // namespace PTS200::Usb
