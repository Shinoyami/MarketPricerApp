// Checks of the texts, the learner and (with a file name) the real price list.
#include "../Game.h"
#include "../Prices.h"
static int g_failed = 0, g_done = 0;
static void Check(bool ok, const char* what) { ++g_done; if (!ok) { ++g_failed; std::printf("FAILED %s\n", what); } }
int main(int argc, char** argv) {
    Texts t; t.Load("data");
    Check(t.Mods() > 12000 && t.Items() > 5000, "tables");
    Check(t.Format("base_fire_damage_resistance_%", 33, 0) == "+33% to Fire Resistance", "resistance");
    Check(t.Format("attack_minimum_added_fire_damage", 5, 9) == "Adds 5 to 9 Fire damage to Attacks", "added damage");
    Check(t.Format("local_attribute_requirements_+%", -25, 0) == "25% reduced Attribute Requirements", "reduced");
    Check(t.Format("base_life_regeneration_rate_per_minute", 600, 0) == "10 Life Regeneration per second", "per minute");
    Check(t.Format("local_critical_strike_chance", 325, 0).find("3.25%") != std::string::npos, "hundredths");
    Check(t.Format("no_such_stat", 1, 0).empty(), "unknown");
    Check(t.Item("metadata/items/rings/fourring4") && t.Item("Metadata/Items/Rings/FourRing4")->name == "Sapphire Ring", "item name");
    Check(t.Unique("Art/2DItems/Amulets/Uniques/Astramentis") == "Astramentis", "unique by art");
    { const ModType* k = t.Mod("JewelUniqueAllocateDisconnectedPassivesAroundKeystone"); Check(k && k->lines.size() == 1 && k->lines[0].stat == "local_unique_jewel_disconnected_passives_can_be_allocated_around_keystone_hash" && !t.Format(k->lines[0].stat, 33979, 0).empty(), "the keystone of From Nothing"); const ModType* g = t.Mod("UniqueGrantsRadianceSkill1"); Check(g && t.Format(g->lines[0].stat, 1, 0) == "Grants Skill: Radiance", "a granted skill"); }
    Check(t.UniqueName("Infernoclasp", "Art/2DItems/Belts/Uniques/Infernoclasp") == "Molten Tenet" && t.UniqueName("Horns of Bynden", "art/2ditems/armours/helmets/uniques/hornsofbrynden") == "Horns of Brynden", "a renamed unique by its picture");
    Check(t.UniqueName("Astramentis", "Art/2DItems/Belts/Uniques/Infernoclasp") == "Astramentis" && t.UniqueName("Goldshaper", "Art/2DItems/Belts/Uniques/Infernoclasp") == "Goldshaper" && t.UniqueName("New One", "art/new") == "New One" && t.UniqueName("", "Art/2DItems/Amulets/Uniques/Astramentis") == "Astramentis" && t.UniqueName("", "art/new").empty(), "every other name stays");
    Learner l; std::srand(7);
    const auto sample = [](int level, bool corrupted, uint32_t at) { static std::vector<uint8_t> r[2]; r[0].assign(Learner::kMods, 0); r[1].assign(Learner::kBase, 0); for (auto& p : r) for (auto& b : p) b = static_cast<uint8_t>(std::rand()); std::memcpy(r[0].data() + at, &level, 4); std::memcpy(r[0].data() + 0x100, &level, 2); r[1][0x51] = corrupted; return &r; };
    for (const auto& [level, bad] : { std::pair{ 80, false }, { 80, true }, { 12, false }, { 65, false }, { 82, true }, { 44, false }, { 30, true } }) { auto& r = *sample(level, bad, 0x21C); l.Teach(Learner::Level, level, r); l.Teach(Learner::Corrupted, bad, r); }
    Check(l.Known(Learner::Level) && l.Known(Learner::Level)->at == 0x21C && l.Known(Learner::Level)->part == 0, "learns the level");
    Check(l.Known(Learner::Corrupted) && l.Known(Learner::Corrupted)->at == 0x51 && l.Known(Learner::Corrupted)->part == 1, "learns corruption");
    Check(!l.Known(Learner::Mirrored), "knows nothing it was not told");
    for (const int level : { 71, 72, 9 }) l.Teach(Learner::Level, level, *sample(level, false, 0x224));
    Check(l.Known(Learner::Level) && l.Known(Learner::Level)->at == 0x224, "learns again after a patch");
    Runes r; r.Load("data/runeshapes.txt");
    const auto offers = [&](int holes, const char* rune, int place, int level, bool plain = false, const char* fixed = "") { Station x; x.holes = holes; x.rune = r.Index(rune); x.place = place; x.plain = plain; x.fixed = fixed; std::string out; for (const auto* one : r.Offers(x, level)) out += std::to_string(one->count) + " " + one->name + "; "; return out; };
    Check(r.Index("Bait") == 33 && r.Name(12) == "Cyclonic" && r.Index("?") == -1, "runes");
    Check(offers(2, "Adaptive", 0, 79).find("1 Exalted Orb; ") != std::string::npos, "a whole rune word");
    Check(offers(2, "Adaptive", 1, 79).find("1 Exalted Orb; ") == std::string::npos, "the rune in another place");
    Check(offers(1, "Tempest", 0, 79).find("Augmentation") == std::string::npos, "too few holes");
    Check(offers(3, "Fire", 0, 3) != offers(3, "Fire", 0, 79), "the level of the area");
    Check(offers(4, "Fire", 0, 79, false, "7SlotChaosOrb10") == "10 Chaos Orb; ", "a settled recipe");
    Check(offers(3, "?", 0, 79).empty() && offers(2, "?", -1, 79, true).size() > 500, "no rune, and one not known");
    if (argc > 1) {
        Prices p(argv[1]);
        for (int i = 0; i < 45 && (p.Get().busy || !p.Get().count); ++i) Sleep(1000);
        const auto s = p.Get();
        std::printf("%zu prices, %s, divine %.2f exalted %.4f chaos, problem '%s' busy %d\n", s.count, s.league.c_str(), s.divine, s.exalted, s.problem.c_str(), s.busy);
        for (const char* n : { "Divine Orb", "Headhunter", "Orb of Annulment", "Uncut Skill Gem (Level 19)", "Astramentis", "Adept Rune", "Omen of Light" }) { Price x; std::printf("  %s: %s\n", n, p.Find(n, x) ? (std::to_string(x.chaos) + " chaos, " + x.category).c_str() : "none"); }
        Check(s.count > 500, "price list");
    }
    std::printf("%d checks, %d failed\n", g_done, g_failed);
    return g_failed;
}
