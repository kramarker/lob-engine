// lob_gateway: order-entry front end for the matching engine.
//
//   lob_gateway [--journal FILE] [--quiet-replay]
//
// Reads commands from stdin (one per line, see include/lob/protocol.hpp) and writes responses to
// stdout. With --journal, previously journaled commands are replayed first, so the book survives
// restarts. A journal write failure is fatal: the process exits and a restart rebuilds state from
// the journal. Example:
//   printf 'NEW 1 SELL LIMIT GTC 101 5\nNEW 2 BUY LIMIT IOC 101 8\nBOOK\n' | lob_gateway

#include <exception>
#include <iostream>
#include <memory>
#include <string>

#include "lob/gateway.hpp"

int main(int argc, char** argv) {
  std::string journal_path;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--journal" && i + 1 < argc) {
      journal_path = argv[++i];
    } else {
      std::cerr << "usage: lob_gateway [--journal FILE]\n";
      return 2;
    }
