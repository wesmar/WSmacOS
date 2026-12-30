// WSmacOS © 2026 Marek Wesołowski - wesmar
// Takes out of a text what tells whose computer it comes from: names of users, the name of the computer, addresses of
// network adapters, security identifiers, and the numbers of its Mac.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace WM {

class Redactor {
public:
    Redactor();  // for this user and computer
    Redactor(std::string user, std::string computer) : m_user(std::move(user)), m_computer(std::move(computer)) {}
    void Add(std::string number) { m_numbers.push_back(std::move(number)); }
    [[nodiscard]] std::string operator()(std::string_view text) const;

private:
    std::string m_user, m_computer;
    std::vector<std::string> m_numbers;
};

}  // namespace WM
