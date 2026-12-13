#pragma once
#include "engine.hpp"
namespace orosi {
struct Rates { std::string date,xml; std::vector<Unit> units; };
Rates readRates(const std::string& xml);
Rates downloadRates();
}
