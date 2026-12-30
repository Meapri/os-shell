#include "calculator.hpp"

#include <charconv>
#include <cmath>

namespace os_shell::menus {
namespace {

// Recursive descent over the text without spaces and commas. NaN is the error value.
class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {}

    std::optional<double> run() {
        const double value = sum();
        if (at_ != text_.size() || !std::isfinite(value)) return std::nullopt;
        return value;
    }
    bool calculated() const { return calculated_; }

private:
    static constexpr int kMaxDepth = 64;

    char peek() const { return at_ < text_.size() ? text_[at_] : '\0'; }
    bool take(char c) {
        if (peek() != c) return false;
        ++at_;
        return true;
    }
    static double fail() { return std::nan(""); }
    static bool startsOperand(char c) { return (c >= '0' && c <= '9') || c == '.' || c == '('; }

    double sum() {
        double value = product();
        for (;;) {
            if (take('+')) value += product();
            else if (take('-')) value -= product();
            else return value;
            calculated_ = true;
        }
    }

    double product() {
        double value = sign();
        for (;;) {
            if (take('*')) value *= sign();
            else if (take('/')) value /= sign();
            // A percent sign after a number was already read as "percent" unless an operand follows
            else if (take('%')) value = std::fmod(value, sign());
            else return value;
            calculated_ = true;
        }
    }

    double sign() {
        if (++depth_ > kMaxDepth) return fail();
        double value;
        if (take('-')) value = -sign();
        else if (take('+')) value = sign();
        else value = power();
        --depth_;
        return value;
    }

    // Binds tighter than a sign on its left, and to the right: -2^2 is -4, 2^3^2 is 512
    double power() {
        const double base = percent();
        if (!take('^')) return base;
        calculated_ = true;
        return std::pow(base, sign());
    }

    double percent() {
        double value = operand();
        while (peek() == '%' && !(at_ + 1 < text_.size() && startsOperand(text_[at_ + 1]))) {
            ++at_;
            value /= 100;
            calculated_ = true;
        }
        return value;
    }

    double operand() {
        if (take('(')) {
            if (++depth_ > kMaxDepth) return fail();
            const double value = sum();
            --depth_;
            return take(')') ? value : fail();
        }
        if (!startsOperand(peek())) return fail();
        double value = 0;
        const char *begin = text_.data() + at_;
        const auto [end, error] =
            std::from_chars(begin, text_.data() + text_.size(), value, std::chars_format::fixed);
        if (error != std::errc{}) return fail();
        at_ += size_t(end - begin);
        return value;
    }

    std::string_view text_;
    size_t at_ = 0;
    int depth_ = 0;
    bool calculated_ = false;
};

} // namespace

std::optional<std::string> calculate(std::string_view text) {
    std::string expression;
    bool forced = false;
    for (size_t i = 0; i < text.size();) {
        const std::string_view rest = text.substr(i);
        const char c = text[i];
        if (rest.starts_with("×") || rest.starts_with("÷")) {
            expression += rest.starts_with("×") ? '*' : '/';
            i += 2;
            continue;
        }
        ++i;
        if (c == ' ' || c == ',') continue;
        if (c == '=' && expression.empty() && !forced) forced = true;
        else if (c == 'x' || c == 'X') expression += '*';
        else if ((c >= '0' && c <= '9') || std::string_view("+-*/%^().").find(c) != std::string_view::npos) expression += c;
        else return std::nullopt;
    }
    Parser parser(expression);
    const auto value = parser.run();
    if (!value || (!forced && !parser.calculated())) return std::nullopt;
    char buffer[48];
    // Twelve digits hide binary rounding: 0.1 + 0.2 is 0.3. Adding zero turns -0 into 0.
    const auto [end, error] =
        std::to_chars(buffer, buffer + sizeof buffer, *value + 0.0, std::chars_format::general, 12);
    if (error != std::errc{}) return std::nullopt;
    return std::string(buffer, end);
}

} // namespace os_shell::menus
