#include <nukleus/protocol/Json.h>

#include <cmath>
#include <limits>

namespace nukleus::json
{
namespace
{
// Doubles at or beyond this magnitude no longer hold every whole number.
constexpr double ExactIntegerLimit = 9007199254740992.0;

void writeWholeNumbers(Json &value)
{
    if (value.is_number_float()) {
        const double number = value.get<double>();
        if (std::floor(number) == number && std::fabs(number) < ExactIntegerLimit)
            value = static_cast<std::int64_t>(number);
    } else if (value.is_structured()) {
        for (auto &item : value) writeWholeNumbers(item);
    }
}

std::string write(Json value, int indent)
{
    writeWholeNumbers(value);
    return value.dump(indent, ' ', false, Json::error_handler_t::replace);
}
} // namespace

const Json &member(const Json &object, std::string_view key)
{
    static const Json absent;
    if (!object.is_object()) return absent;
    const auto found = object.find(key);
    return found == object.end() ? absent : *found;
}

bool has(const Json &object, std::string_view key) { return object.is_object() && object.contains(key); }

const Json &object(const Json &value)
{
    static const Json empty = Json::object();
    return value.is_object() ? value : empty;
}

const Json &array(const Json &value)
{
    static const Json empty = Json::array();
    return value.is_array() ? value : empty;
}

std::string toString(const Json &value, std::string_view fallback)
{
    return value.is_string() ? value.get_ref<const std::string &>() : std::string(fallback);
}

bool toBool(const Json &value, bool fallback) { return value.is_boolean() ? value.get<bool>() : fallback; }

double toDouble(const Json &value, double fallback) { return value.is_number() ? value.get<double>() : fallback; }

int toInt(const Json &value, int fallback)
{
    return isNumberIn(value, std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), true)
        ? static_cast<int>(value.get<double>()) : fallback;
}

bool isNumberIn(const Json &value, double minimum, double maximum, bool integer)
{
    if (!value.is_number()) return false;
    const double number = value.get<double>();
    return std::isfinite(number) && number >= minimum && number <= maximum
        && (!integer || std::floor(number) == number);
}

std::optional<Json> parse(std::string_view text)
{
    bool tooDeep = false;
    const auto limitDepth = [&tooDeep](int depth, Json::parse_event_t event, Json &) {
        if (depth >= MaximumDepth && (event == Json::parse_event_t::object_start || event == Json::parse_event_t::array_start))
            tooDeep = true;
        return !tooDeep;
    };
    auto value = Json::parse(text, limitDepth, false);
    if (tooDeep || value.is_discarded()) return std::nullopt;
    return value;
}

std::string dump(const Json &value) { return write(value, -1); }
std::string dumpIndented(const Json &value) { return write(value, 4) + '\n'; }
} // namespace nukleus::json
