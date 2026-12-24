#include "building_filter.hpp"

#include <cstdlib>
#include <iostream>

using namespace edg_building_actions;

namespace {

int g_passed = 0;

void check(bool cond, const char* label) {
    if (!cond) {
        std::cerr << "[FAIL] " << label << "\n";
        std::abort();
    }
    ++g_passed;
}

}  // namespace

int main() {
    ActiveBuildingContext temple{BuildingEventKind::OnBuilt, "temple", false, 100};
    ActiveBuildingContext wharf{BuildingEventKind::OnDestroyed, "wharf", true, 500};

    // 1. Key matching
    {
        BuildingFilterSpec f;
        f.allowed_keys_lower = {"temple", "cathedral"};
        check(matches_building_filter(f, temple), "temple matches whitelist");
        check(!matches_building_filter(f, wharf), "wharf rejected by whitelist");
    }

    // 2. Manufactory flag
    {
        BuildingFilterSpec f;
        f.require_manufactory = true;
        check(!matches_building_filter(f, temple), "temple is not manufactory");
        check(matches_building_filter(f, wharf), "wharf is manufactory");
    }

    // 3. Cost bounds
    {
        BuildingFilterSpec f;
        f.min_cost = 200;
        f.max_cost = 600;
        check(!matches_building_filter(f, temple), "temple cost 100 < 200");
        check(matches_building_filter(f, wharf), "wharf cost 500 in [200, 600]");
    }

    // 4. Reentrant RAII context stack
    check(current_active_building() == nullptr, "stack initially empty");
    {
        ScopedActiveBuilding outer(temple);
        check(current_active_building() != nullptr, "outer pushed");
        check(current_active_building()->building_key_lower == "temple", "outer is temple");
        {
            ScopedActiveBuilding inner(wharf);
            check(current_active_building()->building_key_lower == "wharf", "inner shadows outer");
            check(current_active_building()->kind == BuildingEventKind::OnDestroyed, "inner kind");
        }
        check(current_active_building()->building_key_lower == "temple", "outer restored after inner pop");
    }
    check(current_active_building() == nullptr, "stack empty after outer pop");

    std::cout << "test_building_filter: all " << g_passed << " checks passed!\n";
    return 0;
}
