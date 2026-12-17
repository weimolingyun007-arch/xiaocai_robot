#include "intent_node/intent_model.hpp"

#include "common/logger.hpp"
#include "common/mcp_client_manager.hpp"

#include <curl/curl.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <stdexcept>
#include <utility>
#include <vector>

namespace xiaocai_robot {

namespace {

using Json = nlohmann::json;

std::vector<std::pair<std::string, std::uint32_t>>
DecodeUtf8(const std::string &text) {
  std::vector<std::pair<std::string, std::uint32_t>> codepoints;
  for (std::size_t offset = 0; offset < text.size();) {
    const auto first = static_cast<unsigned char>(text[offset]);
    std::size_t length = 1;
    std::uint32_t value = first;
    if ((first & 0xE0U) == 0xC0U && offset + 1 < text.size()) {
      length = 2;
      value = first & 0x1FU;
    } else if ((first & 0xF0U) == 0xE0U && offset + 2 < text.size()) {
      length = 3;
      value = first & 0x0FU;
    } else if ((first & 0xF8U) == 0xF0U && offset + 3 < text.size()) {
      length = 4;
      value = first & 0x07U;
    }
    for (std::size_t index = 1; index < length; ++index) {
      value = (value << 6U) |
              (static_cast<unsigned char>(text[offset + index]) & 0x3FU);
    }
    codepoints.emplace_back(text.substr(offset, length), value);
    offset += length;
  }
  return codepoints;
}

bool IsWhitespace(std::uint32_t codepoint) {
  return codepoint == 0x20U || (codepoint >= 0x09U && codepoint <= 0x0DU) ||
         codepoint == 0x00A0U || codepoint == 0x1680U ||
         (codepoint >= 0x2000U && codepoint <= 0x200AU) ||
         codepoint == 0x2028U || codepoint == 0x2029U || codepoint == 0x202FU ||
         codepoint == 0x205FU || codepoint == 0x3000U;
}

std::string RemoveWhitespace(const std::string &text) {
  std::string normalized;
  normalized.reserve(text.size());
  for (const auto &[token, codepoint] : DecodeUtf8(text)) {
    if (!IsWhitespace(codepoint))
      normalized += token;
  }
  return normalized;
}

std::string Trim(std::string text) {
  while (!text.empty() &&
         std::isspace(static_cast<unsigned char>(text.front())))
    text.erase(text.begin());
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    text.pop_back();
  return text;
}

bool IsChineseDigit(const std::string &token) {
  static const std::array<std::string, 13> kDigits{"零", "一", "二", "两", "三",
                                                   "四", "五", "六", "七", "八",
                                                   "九", "十", "百"};
  return std::find(kDigits.begin(), kDigits.end(), token) != kDigits.end();
}

int ChineseNumber(const std::string &text) {
  if (text.empty() || text.size() > 15)
    return -1;
  if (std::all_of(text.begin(), text.end(), [](unsigned char character) {
        return std::isdigit(character);
      })) {
    try {
      return std::stoi(text);
    } catch (const std::exception &) {
      return -1;
    }
  }

  int total = 0;
  int pending = 0;
  for (const auto &[token, codepoint] : DecodeUtf8(text)) {
    (void)codepoint;
    if (token == "十") {
      total += (pending == 0 ? 1 : pending) * 10;
      pending = 0;
    } else if (token == "百") {
      total += (pending == 0 ? 1 : pending) * 100;
      pending = 0;
    } else {
      static const std::array<std::string, 10> kDigits{
          "零", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
      const auto iterator = std::find(kDigits.begin(), kDigits.end(), token);
      if (token == "两")
        pending = 2;
      else if (iterator != kDigits.end())
        pending = static_cast<int>(std::distance(kDigits.begin(), iterator));
      else
        return -1;
    }
  }
  return total + pending;
}

bool FindNumber(const std::string &text, std::size_t from, std::size_t &start,
                std::size_t &end, int &value) {
  const auto codepoints = DecodeUtf8(text);
  std::size_t byte_offset = 0;
  std::size_t token_start = std::string::npos;
  std::string number;
  for (const auto &[token, codepoint] : codepoints) {
    const bool is_ascii_digit =
        token.size() == 1 && std::isdigit(static_cast<unsigned char>(token[0]));
    const bool is_digit = is_ascii_digit || IsChineseDigit(token);
    if (byte_offset >= from && is_digit) {
      if (token_start == std::string::npos)
        token_start = byte_offset;
      number += token;
    } else if (token_start != std::string::npos) {
      start = token_start;
      end = byte_offset;
      value = ChineseNumber(number);
      return value >= 0;
    }
    byte_offset += token.size();
    (void)codepoint;
  }
  if (token_start == std::string::npos)
    return false;
  start = token_start;
  end = text.size();
  value = ChineseNumber(number);
  return value >= 0;
}

std::size_t FindLastAny(const std::string &text,
                        const std::vector<std::string> &markers,
                        std::size_t &marker_length) {
  std::size_t result = std::string::npos;
  marker_length = 0;
  for (const auto &marker : markers) {
    const std::size_t found = text.rfind(marker);
    if (found != std::string::npos &&
        (result == std::string::npos || found > result)) {
      result = found;
      marker_length = marker.size();
    }
  }
  return result;
}

std::string StripCommandPrefix(std::string text,
                               const std::vector<std::string> &prefixes) {
  bool removed = true;
  while (removed) {
    removed = false;
    for (const auto &prefix : prefixes) {
      if (text.rfind(prefix, 0) == 0) {
        text.erase(0, prefix.size());
        removed = true;
        break;
      }
    }
  }
  return Trim(std::move(text));
}

std::string ExtractMusicQuery(const std::string &text) {
  std::string command_text = text;
  std::size_t correction_marker_length = 0;
  const std::size_t correction_position =
      FindLastAny(command_text,
                  {"而是", "其实", "我想说的是", "我的意思是", "我想要的是",
                   "纠正一下，", "更正一下，", "刚才说错了，", "不对，", "不是",
                   "我是想", "我想", "我要"},
                  correction_marker_length);
  if (correction_position != std::string::npos)
    command_text.erase(0, correction_position + correction_marker_length);
  std::string query = StripCommandPrefix(
      std::move(command_text),
      {"小蔡，", "小蔡,",    "能不能",   "可以",     "请你",     "请",
       "麻烦",   "帮我",     "给我",     "播放一下", "播放点",   "我想听一首",
       "我想听", "我想播放", "我想要听", "我想要",   "我是想",   "我想",
       "想听",   "听一首",   "听",       "播放",     "放一点",   "放点",
       "放一首", "放首",     "来一首",   "来首",     "来点音乐", "放音乐",
       "放歌"});
  if (query.rfind("一首", 0) == 0)
    query.erase(0, std::string("一首").size());
  for (const std::string &suffix :
       {"。", "？", "！", "?", "!", "吧", "啊", "呢", "吗"}) {
    if (query.size() >= suffix.size() &&
        query.compare(query.size() - suffix.size(), suffix.size(), suffix) == 0)
      query.erase(query.size() - suffix.size());
  }
  for (const std::string &mark : {"《", "》", "“", "”", "\"", "'"}) {
    std::size_t position = query.find(mark);
    while (position != std::string::npos) {
      query.erase(position, mark.size());
      position = query.find(mark);
    }
  }
  if (query == "音乐" || query == "歌曲" || query == "歌" || query == "听听" ||
      query == "歌听听" || query.empty())
    return {};
  return query;
}

int ExtractVolume(const std::string &text) {
  std::size_t start = 0;
  std::size_t end = 0;
  int value = 0;
  const auto percent = text.rfind("百分之");
  std::size_t marker_length = 0;
  const auto setting = FindLastAny(
      text,
      {"调到", "调成", "设为", "设成", "改成", "改为", "降到", "开到", "拉到"},
      marker_length);
  const auto from = percent != std::string::npos
                        ? percent + std::string("百分之").size()
                    : setting != std::string::npos ? setting + marker_length
                                                   : 0;
  if (!FindNumber(text, from, start, end, value))
    return -1;
  if ((start > 0 && (text[start - 1] == '-' ||
                     (start >= 3 && text.compare(start - 3, 3, "负") == 0))) ||
      text.compare(end, 1, ".") == 0 ||
      text.compare(end, std::string("点").size(), "点") == 0)
    return -1;
  return value <= 150 ? value : -1;
}

std::string ExtractMemoryContent(const std::string &text, bool forget) {
  std::string content_text = text;
  std::size_t correction_marker_length = 0;
  const std::size_t correction_position = FindLastAny(
      content_text,
      {"而是", "其实", "我的意思是", "我想说的是", "我想要的是", "纠正一下，",
       "更正一下，", "刚才说错了，", "不对，", "不是"},
      correction_marker_length);
  if (correction_position != std::string::npos)
    content_text.erase(0, correction_position + correction_marker_length);
  const std::vector<std::string> action_markers =
      forget
          ? std::vector<std::string>{"不要记得", "别再记得", "忘掉", "忘记",
                                     "删除",     "清除",     "移除"}
          : std::vector<std::string>{"记住", "记得", "保存", "记下来", "记录"};
  std::size_t action_marker_length = 0;
  const std::size_t action_position =
      FindLastAny(content_text, action_markers, action_marker_length);
  if (action_position != std::string::npos && action_position > 0) {
    const std::size_t action_end = action_position + action_marker_length;
    const bool trailing_le =
        content_text.compare(action_end, std::string("了").size(), "了") == 0 &&
        action_end + std::string("了").size() == content_text.size();
    if (action_end == content_text.size() || trailing_le)
      content_text.erase(action_position);
  }
  const std::vector<std::string> prefixes =
      forget
          ? std::vector<std::string>{"请帮我", "帮我",     "请",       "忘掉",
                                     "忘记",   "不要记得", "别再记得", "你忘掉",
                                     "你忘记", "删除",     "清除",     "移除",
                                     "把",     "请把",     "我要",     "我想要"}
          : std::vector<std::string>{
                "请帮我", "帮我",   "请",   "你记住", "你记得", "记住",  "记得",
                "保存",   "记下来", "记录", "把",     "我要",   "我想要"};
  return StripCommandPrefix(std::move(content_text), prefixes);
}

bool ExtractReminder(const std::string &text, int &delay_seconds,
                     std::string &content) {
  std::size_t number_start = 0;
  std::size_t number_end = 0;
  int amount = 0;
  if (!FindNumber(text, 0, number_start, number_end, amount) || amount <= 0)
    return false;

  std::size_t unit_start = number_end;
  if (text.compare(unit_start, std::string("个").size(), "个") == 0)
    unit_start += std::string("个").size();
  int seconds_per_unit = 0;
  std::size_t unit_length = 0;
  if (text.compare(unit_start, std::string("秒").size(), "秒") == 0) {
    seconds_per_unit = 1;
    unit_length = std::string("秒").size();
    if (text.compare(unit_start, std::string("秒钟").size(), "秒钟") == 0)
      unit_length = std::string("秒钟").size();
  } else if (text.compare(unit_start, std::string("分钟").size(), "分钟") ==
             0) {
    seconds_per_unit = 60;
    unit_length = std::string("分钟").size();
  } else if (text.compare(unit_start, std::string("小时").size(), "小时") ==
             0) {
    seconds_per_unit = 3600;
    unit_length = std::string("小时").size();
  } else if (text.compare(unit_start, std::string("天").size(), "天") == 0) {
    seconds_per_unit = 86400;
    unit_length = std::string("天").size();
  } else {
    return false;
  }
  const std::size_t after_unit = unit_start + unit_length;
  if (text.compare(after_unit, std::string("后").size(), "后") != 0)
    return false;
  std::size_t content_start = text.find("提醒我", after_unit);
  std::size_t marker_length = std::string("提醒我").size();
  if (content_start == std::string::npos) {
    content_start = text.find("叫我", after_unit);
    marker_length = std::string("叫我").size();
  }
  if (content_start == std::string::npos)
    return false;
  content = text.substr(content_start + marker_length);
  content = StripCommandPrefix(content, {"再"});
  if (content.empty())
    return false;
  const long long seconds = static_cast<long long>(amount) * seconds_per_unit;
  if (seconds > 30LL * 86400LL)
    return false;
  delay_seconds = static_cast<int>(seconds);
  return true;
}

// The model selects the action. Check that state-changing actions have
// evidence in the utterance before reusing the existing ROS payload parsers.
bool ContainsAny(const std::string &text,
                 std::initializer_list<const char *> terms) {
  return std::any_of(terms.begin(), terms.end(), [&](const char *term) {
    return text.find(term) != std::string::npos;
  });
}

bool HasCommandEvidence(const std::string &label, const std::string &text,
                        bool correction) {
  if (ContainsAny(text, {"假如", "假设", "举例", "是什么意思", "怎么实现",
                         "如果", "这句话", "怎么理解", "在聊怎么", "讨论",
                         "没有叫你", "没叫你", "并没有"}))
    return false;
  std::string command = text;
  if (correction) {
    std::size_t length = 0;
    const auto start = FindLastAny(
        text, {"而是", "是要", "我是", "其实", "才是", "意思是"}, length);
    if (start != std::string::npos)
      command.erase(0, start + length);
  }
  if (label != "music_stop" && label != "memory_forget" &&
      label != "music_pause" && label != "quiet_on" &&
      ContainsAny(command, {"不要", "别", "没有让", "不想", "不需要", "不准",
                            "并非", "请勿", "不是"}))
    return false;
  if (label == "music_play")
    return ContainsAny(command, {"播放", "点歌", "想听", "放", "来首", "来一首",
                                 "来点音乐", "播一首"}) &&
           !ContainsAny(command, {"音量", "暂停", "停止", "继续", "恢复",
                                  "下一首", "上一首"});
  if (label == "music_pause")
    return !ContainsAny(command,
                        {"不许暂停", "不要暂停", "不要停", "别暂停", "别停"}) &&
           ContainsAny(command,
                       {"暂停", "先停一下", "先停一会", "先停", "暂时别",
                        "先别放", "先不要继续", "按停", "停一停"});
  if (label == "music_resume")
    return ContainsAny(command,
                       {"继续", "接着", "恢复", "续上", "重新开始", "接下来"});
  if (label == "music_stop")
    return !ContainsAny(command, {"别停止", "别停歌", "不要停", "别停下",
                                  "别停播", "不要停止"}) &&
           ContainsAny(command, {"停止", "停歌", "关掉音乐", "别放", "别再放",
                                 "别播", "不用放", "不要再放"});
  if (label == "music_next")
    return ContainsAny(command, {"下一首", "切歌", "换歌", "换一首", "换首",
                                 "下首", "下一曲", "跳过", "跳过去", "别的歌",
                                 "后面一首", "下一支"});
  if (label == "music_previous")
    return ContainsAny(command, {"上一首", "前一首", "刚才那首", "上首",
                                 "上一曲", "前面的歌", "前面一首", "之前的音乐",
                                 "之前那首", "回退"});
  if (label == "volume_set")
    return ContainsAny(command, {"音量", "声音", "喇叭"}) &&
           ContainsAny(command, {"调", "设", "改", "变", "开", "降", "拉"});
  const bool sound =
      ContainsAny(command, {"音量", "声音", "音响", "听不清", "太响", "太吵"});
  if (label == "volume_up")
    return sound &&
           ContainsAny(command, {"大", "高", "响", "听不清", "增加"}) &&
           !ContainsAny(command,
                        {"太", "小点", "低点", "调低", "调小", "降低"});
  if (label == "volume_down")
    return sound &&
           ContainsAny(command, {"小", "低", "降", "太大", "太响", "太吵"});
  if (label == "quiet_on")
    return !ContainsAny(command, {"不要开启", "别开", "不想"}) &&
           ContainsAny(command, {"免打扰", "安静模式", "安静点", "安静一会",
                                 "别打扰"}) &&
           !ContainsAny(command, {"关闭", "取消", "退出", "解除"});
  if (label == "quiet_off")
    return ContainsAny(command, {"免打扰", "安静模式", "正常说话"}) &&
           ContainsAny(command,
                       {"关闭", "取消", "退出", "解除", "恢复", "正常"});
  if (label == "memory_save")
    return ContainsAny(command, {"记住", "保存", "记下来", "记一下", "记录"}) &&
           !ContainsAny(command, {"记住了什么", "记住什么"});
  if (label == "memory_forget")
    return ContainsAny(command, {"忘记", "忘掉", "删除", "清除", "不要记得",
                                 "别再记得"}) &&
           !ContainsAny(command, {"别忘", "不要忘", "不要删", "别删"});
  return label != "reminder_create" || ContainsAny(command, {"提醒我", "叫我"});
}

IntentResult Route(const std::string &label, const std::string &text,
                   bool correction) {
  IntentResult result;
  result.normalized_text = text;
  if (!HasCommandEvidence(label, text, correction))
    return result;
  if (label == "music_play") {
    result.payload =
        MusicIntent{common::MusicAction::Play, ExtractMusicQuery(text)};
  } else if (label == "music_pause") {
    result.payload = MusicIntent{common::MusicAction::Pause, {}};
  } else if (label == "music_resume") {
    result.payload = MusicIntent{common::MusicAction::Resume, {}};
  } else if (label == "music_stop") {
    result.payload = MusicIntent{common::MusicAction::Stop, {}};
  } else if (label == "music_next") {
    result.payload = MusicIntent{common::MusicAction::Next, {}};
  } else if (label == "music_previous") {
    result.payload = MusicIntent{common::MusicAction::Previous, {}};
  } else if (label == "volume_get") {
    result.payload = DialogueIntent{common::IntentType::VolumeGet};
  } else if (label == "volume_set") {
    const int percent = ExtractVolume(text);
    result.payload =
        percent < 0
            ? IntentPayload{ChatIntent{}}
            : IntentPayload{VolumeIntent{common::VolumeAction::Set, percent}};
  } else if (label == "volume_up") {
    result.payload = VolumeIntent{common::VolumeAction::Up};
  } else if (label == "volume_down") {
    result.payload = VolumeIntent{common::VolumeAction::Down};
  } else if (label == "quiet_off") {
    result.payload = DialogueIntent{common::IntentType::QuietOff};
  } else if (label == "quiet_on") {
    result.payload = DialogueIntent{common::IntentType::QuietOn};
  } else if (label == "memory_list") {
    result.payload = MemoryIntent{common::MemoryOperation::ListFacts};
  } else if (label == "memory_forget") {
    const std::string content = ExtractMemoryContent(text, true);
    result.payload = content.empty()
                         ? IntentPayload{ChatIntent{}}
                         : IntentPayload{MemoryIntent{
                               common::MemoryOperation::ForgetFact, content}};
  } else if (label == "memory_save") {
    const std::string content = ExtractMemoryContent(text, false);
    result.payload = content.empty()
                         ? IntentPayload{ChatIntent{}}
                         : IntentPayload{MemoryIntent{
                               common::MemoryOperation::SaveFact, content}};
  } else if (label == "reminder_create") {
    int delay_seconds = 0;
    std::string content;
    result.payload =
        ExtractReminder(text, delay_seconds, content)
            ? IntentPayload{MemoryIntent{common::MemoryOperation::AddReminder,
                                         content, delay_seconds}}
            : IntentPayload{
                  DialogueIntent{common::IntentType::ReminderClarify}};
  } else if (label == "reminder_clarify") {
    result.payload = DialogueIntent{common::IntentType::ReminderClarify};
  } else {
    result.payload = ChatIntent{};
  }
  return result;
}

} // namespace

namespace {

constexpr std::pair<const char *, const char *> kLabels[] = {
    {"回答", "local_reply"},
    {"转云端", "chat"},
    {"查时间", "time"},
    {"查天气", "weather"},
    {"查音量", "volume_get"},
    {"设音量", "volume_set"},
    {"调大音量", "volume_up"},
    {"调小音量", "volume_down"},
    {"查音乐", "music_status"},
    {"播放音乐", "music_play"},
    {"暂停音乐", "music_pause"},
    {"恢复音乐", "music_resume"},
    {"停止音乐", "music_stop"},
    {"下一首", "music_next"},
    {"上一首", "music_previous"},
    {"开启免打扰", "quiet_on"},
    {"关闭免打扰", "quiet_off"},
    {"保存记忆", "memory_save"},
    {"删除记忆", "memory_forget"},
    {"查询记忆", "memory_list"},
    {"创建提醒", "reminder_create"},
    {"补充提醒", "reminder_clarify"},
};

std::string RouteGrammar() {
  std::string grammar{"root ::= ("};
  for (const auto &[name, label] : kLabels) {
    if (name != kLabels[0].first)
      grammar += " | ";
    grammar += Json(name).dump();
  }
  return grammar + ") \"!\"?\n";
}

enum PromptIndex { RoutePrompt, ReplyPrompt, WeatherPrompt };

std::array<std::string, 3>
ReadPrompts(const std::filesystem::path &config_path) {
  const auto path = config_path.parent_path() / "route_prompt.txt";
  std::ifstream file(path);
  if (!file)
    throw std::runtime_error("Cannot open local intent prompt: " +
                             path.string());
  std::array<std::string, 3> prompts;
  for (auto &prompt : prompts) {
    if (!std::getline(file, prompt) ||
        (prompt = Trim(std::move(prompt))).empty())
      throw std::runtime_error("Missing model prompt in " + path.string());
  }
  return prompts;
}

std::size_t AppendResponse(char *data, std::size_t size, std::size_t count,
                           void *response) {
  auto &out = *static_cast<std::string *>(response);
  constexpr std::size_t kMaxResponseBytes = 65536;
  if (size != 0 && count > (kMaxResponseBytes - out.size()) / size)
    return 0;
  out.append(data, size * count);
  return size * count;
}

int AbortTransfer(void *data, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  return (*static_cast<const std::function<bool()> *>(data))() ? 1 : 0;
}

Json CallTool(McpClientManager &client, const char *name, const Json &args) {
  // The MCP client validates tool calls against its discovered tool catalog.
  client.Tools();
  return Json::parse(client.Call(name, args.dump()));
}

bool IsCitySpan(const std::string &text, const std::string &city) {
  return !city.empty() && city.size() <= 128 &&
         text.find(city) != std::string::npos &&
         !ContainsAny(city,
                      {"哪里", "我这里", "本地", "这里", "这儿", "今天", "明天",
                       "后天", "天气", "下雨", "气温", "温度", "不知道"});
}

constexpr const char *kUnavailableWeather = "天气暂时查不到。";

int WeatherDay(const std::string &text) {
  if (ContainsAny(text, {"大后天"}))
    return 3;
  if (ContainsAny(text, {"后天"}))
    return 2;
  if (ContainsAny(text, {"明天", "明早", "明晚"}))
    return 1;
  if (ContainsAny(text, {"下周", "下个月", "昨天", "前天", "上周", "周末", "号",
                         "星期"}))
    return -1;
  return 0;
}

LocalReply WeatherReply(const Json &result) {
  const auto &forecast = result.at("forecast");
  std::string reply = result.at("location").at("city").get<std::string>();
  reply += result.value("day_offset", 0) == 0
               ? "今天"
               : result.at("date").get<std::string>();
  reply += forecast.at("description").get<std::string>() + "，最低" +
           std::to_string(forecast.at("temperature_min_c").get<int>()) +
           "度，最高" +
           std::to_string(forecast.at("temperature_max_c").get<int>()) + "度";
  const auto &rain = forecast.at("precipitation_probability_percent");
  if (rain.is_number_integer())
    reply += "，降水概率百分之" + std::to_string(rain.get<int>());
  return {reply + "。"};
}

} // namespace

IntentModel::IntentModel(const IntentSettings &settings,
                         const std::filesystem::path &config_path)
    : settings_(settings), prompts_(ReadPrompts(config_path)),
      route_grammar_(RouteGrammar()),
      mcp_client_(std::make_unique<McpClientManager>(settings.mcp_url, 18)),
      pending_weather_day_(0), weather_deadline_() {
  if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
    throw std::runtime_error("Cannot initialize local model HTTP client");
}

IntentModel::~IntentModel() {
  mcp_client_.reset();
  curl_global_cleanup();
}

std::string
IntentModel::ClientCompletion(const std::string &prompt,
                              const std::string &text,
                              const std::string &grammar, int max_tokens,
                              const std::function<bool()> &cancelled) const {
  if (cancelled())
    throw std::runtime_error("intent request cancelled");
  Json request = {{"model", settings_.model},
                  {"messages",
                   {{{"role", "system"}, {"content", prompt}},
                    {{"role", "user"}, {"content", text}}}},
                  {"temperature", 0},
                  {"max_tokens", max_tokens},
                  {"cache_prompt", true},
                  {"stream", false},
                  {"chat_template_kwargs", {{"enable_thinking", false}}}};
  if (!grammar.empty())
    request["grammar"] = grammar;
  const auto body =
      request.dump(-1, ' ', false, Json::error_handler_t::replace);
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(),
                                                           curl_easy_cleanup);
  std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(
      curl_slist_append(nullptr, "Content-Type: application/json"),
      curl_slist_free_all);
  if (!curl || !headers)
    throw std::runtime_error("Cannot initialize local model request");
  std::string response;
  curl_easy_setopt(curl.get(), CURLOPT_URL, settings_.api_url.c_str());
  curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
  curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, body.c_str());
  curl_easy_setopt(curl.get(), CURLOPT_PROXY, "");
  curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 1000L);
  curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT,
                   static_cast<long>(settings_.timeout_seconds));
  curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, AppendResponse);
  curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &response);
  curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, AbortTransfer);
  curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA,
                   const_cast<void *>(static_cast<const void *>(&cancelled)));
  const auto status = curl_easy_perform(curl.get());
  long http_status = 0;
  curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &http_status);
  if (status != CURLE_OK || http_status != 200)
    throw std::runtime_error("Local model request failed: " +
                             std::string(curl_easy_strerror(status)) +
                             " (HTTP " + std::to_string(http_status) + ")");
  const auto reply = Json::parse(response);
  const auto &choice = reply.at("choices").at(0);
  if (choice.value("finish_reason", "") != "stop")
    throw std::runtime_error("Local model did not finish its response");
  return Trim(choice.at("message").at("content").get<std::string>());
}

LocalReply IntentModel::ClientTime(const std::string &text) {
  const bool weekday = ContainsAny(text, {"星期", "礼拜", "周几"});
  const bool date = ContainsAny(text, {"日期", "几号", "几月", "哪天", "哪年"});
  const std::string format = weekday ? "+%u" : date ? "+%Y-%m-%d" : "+%H:%M";
  const auto result = CallTool(*mcp_client_, "execute_command",
                               {{"command", "date"}, {"args", {format}}});
  if (!result.value("ok", false))
    return {"时间暂时查不到。"};
  const auto stamp = Trim(result.at("stdout").get<std::string>());
  if (weekday && stamp.size() == 1 && stamp.front() >= '1' &&
      stamp.front() <= '7') {
    constexpr const char *days[] = {"一", "二", "三", "四", "五", "六", "日"};
    return {std::string("今天是星期") + days[stamp.front() - '1'] + "。"};
  }
  if (date && stamp.size() == 10 && stamp[4] == '-' && stamp[7] == '-')
    return {"今天是" + stamp.substr(0, 4) + "年" + stamp.substr(5, 2) + "月" +
            stamp.substr(8, 2) + "日。"};
  if (!date && !weekday && stamp.size() == 5 && stamp[2] == ':')
    return {"现在是" + stamp.substr(0, 2) + "点" + stamp.substr(3, 2) + "分。"};
  return {"时间暂时查不到。"};
}

LocalReply IntentModel::ClientWeather(const std::string &text,
                                      bool is_follow_up,
                                      const std::function<bool()> &cancelled) {
  int day = WeatherDay(text);
  if (is_follow_up && day == 0 && !ContainsAny(text, {"今天", "现在", "今日"}))
    day = pending_weather_day_;
  weather_deadline_ = {};
  if (day < 0)
    return {"我可以查未来七天的天气，请再说一下想查哪天。", true};
  auto city = ClientCompletion(prompts_[WeatherPrompt], text,
                               "root ::= [^\\r\\n]+\n", 24, cancelled);
  if (cancelled())
    return {};
  const bool short_location =
      is_follow_up && text.size() <= 30 &&
      !ContainsAny(text, {"天气", "雨", "温度", "今天", "明天", "后天", "什么",
                          "怎么", "？", "吗", "转云端"});
  if (!IsCitySpan(text, city) && short_location && IsCitySpan(text, text))
    city = text;
  if (!IsCitySpan(text, city)) {
    pending_weather_day_ = day;
    weather_deadline_ =
        std::chrono::steady_clock::now() + std::chrono::seconds(30);
    return {"你想查哪个城市的天气？", true};
  }
  if (cancelled())
    return {};
  const auto result = CallTool(*mcp_client_, "get_weather",
                               {{"city", city}, {"day_offset", day}});
  if (result.value("ok", false))
    return WeatherReply(result);
  const auto code = result.value("error_code", "");
  if (code == "location_ambiguous" || code == "location_not_found") {
    pending_weather_day_ = day;
    weather_deadline_ =
        std::chrono::steady_clock::now() + std::chrono::seconds(30);
    return {code == "location_ambiguous"
                ? "有几个同名城市，你能补充一下省份或国家吗？"
                : "没找到这个城市，你能再说一下城市名吗？",
            true};
  }
  return {kUnavailableWeather};
}

IntentPrediction IntentModel::Infer(const std::string &text,
                                    const std::string &previous_label,
                                    const std::function<bool()> &cancelled) {
  IntentPrediction prediction;
  prediction.label = "chat";
  prediction.result.normalized_text = Trim(text);
  const std::string input = RemoveWhitespace(text);
  if (input.empty()) {
    prediction.result.normalized_text.clear();
    return prediction;
  }
  if (input.size() > 768 || input.find("<|") != std::string::npos)
    return prediction;
  const bool weather_follow_up =
      std::chrono::steady_clock::now() < weather_deadline_;
  try {
    auto answer = ClientCompletion(prompts_[RoutePrompt], text, route_grammar_,
                                   12, cancelled);
    if (cancelled())
      return prediction;
    const bool is_correction = !answer.empty() && answer.back() == '!';
    if (is_correction)
      answer.pop_back();
    for (const auto &[name, label] : kLabels) {
      if (answer == name) {
        prediction.label = label;
        break;
      }
    }
    prediction.is_correction =
        is_correction && !previous_label.empty() &&
        ContainsAny(input, {"不对", "纠正", "更正", "说错", "讲错", "意思是",
                            "不是", "想说的是", "想要的是"});
    if (prediction.label == "weather" ||
        (weather_follow_up &&
         (prediction.label == "local_reply" || prediction.label == "chat"))) {
      prediction.label = "weather";
      prediction.result.payload =
          ClientWeather(input, weather_follow_up, cancelled);
      return prediction;
    }
    weather_deadline_ = {};
    if (prediction.label == "time") {
      prediction.result.payload = ClientTime(input);
    } else if (prediction.label == "music_status") {
      const auto result =
          CallTool(*mcp_client_, "music_control", {{"action", "status"}});
      const auto title = result.value("title", "");
      prediction.result.payload =
          LocalReply{!result.value("ok", false) ? "音乐状态暂时查不到。"
                     : title.empty()            ? "现在没有播放歌曲。"
                                     : "当前曲目是《" + title + "》。"};
    } else if (prediction.label == "local_reply") {
      // Keep factual explanations with the dialogue model until local answers
      // can be verified reliably.
      if (ContainsAny(input, {"为什么", "为何", "怎么回事", "什么原因", "原理",
                              "如何形成", "怎么形成", "如何产生", "怎么产生",
                              "是什么", "有什么区别", "多少", "几天", "几岁",
                              "哪一年", "哪个国家", "几条腿", "几个月"}) &&
          !ContainsAny(input, {"你叫什么", "你是谁", "你是什么"})) {
        prediction.label = "chat";
        return prediction;
      }
      const auto reply = ClientCompletion(
          prompts_[ReplyPrompt], text, "root ::= [^\\r\\n]+\n", 56, cancelled);
      if (reply.empty() || reply == "转云端" ||
          std::any_of(std::begin(kLabels), std::end(kLabels),
                      [&](const auto &label) { return reply == label.first; }))
        prediction.label = "chat";
      else
        prediction.result.payload = LocalReply{reply};
    } else {
      prediction.result.payload =
          Route(prediction.label, input, prediction.is_correction).payload;
      if (std::holds_alternative<ChatIntent>(prediction.result.payload))
        prediction.label = "chat";
    }
  } catch (const std::exception &error) {
    if (!cancelled())
      LOG_WARN("Local intent processing failed: {}", error.what());
    if (prediction.label == "weather" && !cancelled())
      prediction.result.payload = LocalReply{kUnavailableWeather};
    else if (prediction.label == "time" || prediction.label == "music_status")
      prediction.result.payload = LocalReply{"这个信息暂时查不到。"};
    else
      prediction.label = "chat";
  }
  return prediction;
}

} // namespace xiaocai_robot
