// Interactive / scriptable front-end. Reads commands from stdin, prints every
// engine event. The engine starts in the Closed session.
//
//   session closed|preopen|open|halted
//   buy  <id> <qty> <price> [gtc|day|ioc|fok] [post] [owner=N]
//   sell <id> <qty> <price> [gtc|day|ioc|fok] [post] [owner=N]
//   mbuy <id> <qty> [fok] [owner=N]          market buy
//   msell <id> <qty> [fok] [owner=N]         market sell
//   cancel <id> [owner=N]
//   modify <id> <price> <total_qty> [owner=N]
//   book [levels]
//   # comment

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "ob/listeners.hpp"
#include "ob/matching_engine.hpp"

using namespace ob;

namespace {

struct PrintingListener {
  RecordingListener rec;
  void flush() {
    for (const Event& e : rec.events) std::printf("  %s\n", e.to_string().c_str());
    rec.events.clear();
  }
  void on_order(const Order& o, OrderState f, Reason r) { rec.on_order(o, f, r); }
  void on_trade(const Trade& t) { rec.on_trade(t); }
  void on_reject(OrderId id, OwnerId o, Command c, Reason r) { rec.on_reject(id, o, c, r); }
  void on_session(SessionState f, SessionState t) { rec.on_session(f, t); }
};

// Whole-token integer parse. istream >> and stoul would wrap negative ids and
// quantities, truncate owners to 32 bits (acting for a different owner) and
// ignore trailing garbage.
template <class T>
T parse_int(const std::string& tok, const char* what) {
  T v{};
  const char* end = tok.data() + tok.size();
  const auto [ptr, ec] = std::from_chars(tok.data(), end, v);
  if (ec != std::errc{} || ptr != end) throw std::invalid_argument("bad " + std::string(what) + " '" + tok + "'");
  return v;
}

template <class T>
T next_int(std::istringstream& in, const char* what) {
  std::string tok;
  if (!(in >> tok)) throw std::invalid_argument("missing " + std::string(what));
  return parse_int<T>(tok, what);
}

bool parse_owner_flag(const std::string& tok, OwnerId& out) {
  if (tok.rfind("owner=", 0) != 0) return false;
  out = parse_int<OwnerId>(tok.substr(6), "owner");
  return true;
}

void expect_end(std::istringstream& in) {
  std::string tok;
  if (in >> tok) throw std::invalid_argument("unexpected '" + tok + "'");
}

OwnerId parse_owner(std::istringstream& in) {
  std::string tok;
  OwnerId owner = 0;
  if (in >> tok && !parse_owner_flag(tok, owner)) throw std::invalid_argument("unknown flag '" + tok + "'");
  expect_end(in);
  return owner;
}

bool parse_session(const std::string& s, SessionState& out) {
  if (s == "closed") out = SessionState::Closed;
  else if (s == "preopen") out = SessionState::PreOpen;
  else if (s == "open") out = SessionState::Open;
  else if (s == "halted" || s == "halt") out = SessionState::Halted;
  else return false;
  return true;
}

void parse_flags(std::istringstream& in, NewOrder& r) {
  std::string tok;
  bool have_tif = false, have_owner = false;
  auto once = [&](bool& seen) {
    if (std::exchange(seen, true)) throw std::invalid_argument("conflicting flag '" + tok + "'");
  };
  while (in >> tok) {
    if (tok == "gtc" || tok == "day" || tok == "ioc" || tok == "fok") once(have_tif);
    if (tok.rfind("owner=", 0) == 0) once(have_owner);
    if (tok == "gtc") r.tif = TimeInForce::GTC;
    else if (tok == "day") r.tif = TimeInForce::Day;
    else if (tok == "ioc") r.tif = TimeInForce::IOC;
    else if (tok == "fok") r.tif = TimeInForce::FOK;
    else if (tok == "post") r.post_only = true;
    else if (!parse_owner_flag(tok, r.owner)) throw std::invalid_argument("unknown flag '" + tok + "'");
  }
}

template <class E>
void print_book(const E& eng, std::size_t depth) {
  std::vector<std::string> asks;
  eng.for_each_level(Side::Sell, depth, [&](Price p, Qty q, std::uint32_t n) {
    char buf[96];
    std::snprintf(buf, sizeof buf, "             | %10lld | %8llu (%u)", (long long)p, (unsigned long long)q, n);
    asks.emplace_back(buf);
  });
  std::printf("  session=%s  resting=%zu\n", std::string(to_string(eng.session())).c_str(), eng.resting_orders());
  std::printf("      bid qty  |    price   |  ask qty\n");
  for (auto it = asks.rbegin(); it != asks.rend(); ++it) std::printf("  %s\n", it->c_str());
  eng.for_each_level(Side::Buy, depth, [&](Price p, Qty q, std::uint32_t n) {
    std::printf("  %8llu (%u) | %10lld |\n", (unsigned long long)q, n, (long long)p);
  });
}

}  // namespace

int main() {
  PrintingListener l;
  MatchingEngine<PrintingListener> eng(EngineConfig{1, 1'000'000, 1u << 16}, l);
  std::string line;
  while (std::getline(std::cin, line)) {
    const std::size_t start = line.find_first_not_of(" \t\r");
    if (start == std::string::npos || line[start] == '#') {
      if (start != std::string::npos) std::printf("%s\n", line.c_str());
      continue;
    }
    std::printf("> %s\n", line.c_str());
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    try {
      if (cmd == "session") {
        std::string s;
        SessionState st;
        if (!(in >> s) || !parse_session(s, st)) throw std::invalid_argument("bad session");
        expect_end(in);
        eng.set_session(st);
      } else if (cmd == "buy" || cmd == "sell") {
        NewOrder r;
        r.side = cmd == "buy" ? Side::Buy : Side::Sell;
        r.id = next_int<OrderId>(in, "id");
        r.qty = next_int<Qty>(in, "qty");
        r.price = next_int<Price>(in, "price");
        parse_flags(in, r);
        eng.submit(r);
      } else if (cmd == "mbuy" || cmd == "msell") {
        NewOrder r;
        r.side = cmd == "mbuy" ? Side::Buy : Side::Sell;
        r.type = OrderType::Market;
        r.tif = TimeInForce::IOC;
        r.id = next_int<OrderId>(in, "id");
        r.qty = next_int<Qty>(in, "qty");
        parse_flags(in, r);
        eng.submit(r);
      } else if (cmd == "cancel") {
        const auto id = next_int<OrderId>(in, "id");
        eng.cancel(id, parse_owner(in));
      } else if (cmd == "modify") {
        const auto id = next_int<OrderId>(in, "id");
        const auto p = next_int<Price>(in, "price");
        const auto q = next_int<Qty>(in, "total_qty");
        eng.modify(id, p, q, parse_owner(in));
      } else if (cmd == "book") {
        std::size_t depth = 10;
        if (std::string tok; in >> tok) depth = parse_int<std::size_t>(tok, "levels");
        expect_end(in);
        print_book(eng, depth);
      } else {
        throw std::invalid_argument("unknown command '" + cmd + "'");
      }
    } catch (const std::exception& e) {
      std::printf("  error: %s\n", e.what());
    }
    l.flush();
  }
  return 0;
}
