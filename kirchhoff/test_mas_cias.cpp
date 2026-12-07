// Minimal dependency-free unit tests for mas_to_cias (ideal coupled-inductor leaf).
#include "MasConverter.hpp"
#include "Fidelity.hpp"
#include <nlohmann/json.hpp>
#include <cmath>
#include <functional>
#include <optional>
#include <iostream>

using nlohmann::json;
using PEAS::Fidelity;

#include <catch2/catch_test_macros.hpp>
#define CHECK_MSG(cond, ...) do { INFO(__VA_ARGS__); CHECK(cond); } while (0)
#define CHECK_THROWS_MSG(expr, ...) do { INFO(__VA_ARGS__); CHECK_THROWS(expr); } while (0)

// ABT #3021 (WP0 A part 2) helper. Non-aborting: the reason enum of the MasConversionError the call throws, or an
// empty optional when it does not throw one (that fails the CHECK it feeds and the test case goes on).
template <class F>
static std::optional<MAS::MasErrorReason> refusal(F&& f) {
    try {
        f();
    } catch (const MAS::MasConversionError& e) {
        return e.reason();
    } catch (const std::exception&) {
        return std::nullopt;
    }
    return std::nullopt;
}

static double atom_lp(const json& leaf) {
    return leaf.at("components").at(0).at("data").at("inputs").at("designRequirements")
               .at("magnetizingInductance").at("nominal").get<double>();
}
static const json& atom_ratios(const json& leaf) {
    return leaf.at("components").at(0).at("data").at("inputs").at("designRequirements").at("turnsRatios");
}

TEST_CASE("MAS mas_to_cias", "[mas]") {
    // ideal flyback transformer: Lp = 1mH, one secondary, n = 4
    json doc = json::parse(R"({
        "magnetic": {},
        "inputs": { "designRequirements": {
            "magnetizingInductance": { "nominal": 1e-3 },
            "turnsRatios": [ { "nominal": 4.0 } ] } }
    })");
    json leaf = MAS::mas_to_cias(doc, Fidelity(Fidelity::Origin::REQUIREMENTS));

    // 2-winding transformer -> 4 winding terminals, ONE magnetic component (coupling stays inside it)
    CHECK_MSG(leaf.at("ports").size() == 4, "ideal: 4 winding terminals (1 pri + 1 sec)");
    CHECK_MSG(leaf.at("ports").at(0).at("name") == "primary_start", "ideal: port[0]=primary_start");
    CHECK_MSG(leaf.at("ports").at(2).at("name") == "secondary1_start", "ideal: port[2]=secondary1_start");
    CHECK_MSG(leaf.at("components").size() == 1, "ideal: ONE magnetic component (not L+L+K edges)");
    CHECK_MSG(leaf.at("components").at(0).at("name") == "T", "ideal: component T");
    CHECK_MSG(atom_lp(leaf) == 1e-3, "ideal: Lp from magnetizingInductance (1mH)");
    CHECK_MSG((atom_ratios(leaf).size() == 1 && atom_ratios(leaf).at(0).at("nominal") == 4.0),
          "ideal: turnsRatios carried (n=4)");
    CHECK_MSG(leaf.at("connections").size() == 4, "ideal: 4 winding nets");

    // two-secondary transformer -> 6 terminals
    json doc2 = json::parse(R"({
        "magnetic": {},
        "inputs": { "designRequirements": {
            "magnetizingInductance": { "minimum": 0.9e-3, "maximum": 1.1e-3 },
            "turnsRatios": [ { "nominal": 4.0 }, { "nominal": 2.0 } ] } }
    })");
    json leaf2 = MAS::mas_to_cias(doc2, Fidelity(Fidelity::Origin::REQUIREMENTS));
    CHECK_MSG(leaf2.at("ports").size() == 6, "two-secondary: 6 terminals");
    CHECK_MSG(atom_lp(leaf2) == 1e-3, "two-secondary: Lp resolves (min+max)/2 = 1mH");

    // DATASHEET without a bound part / MKF_MODEL without an exported subcircuit must throw
    bool d1 = false, d2 = false;
    try { MAS::mas_to_cias(doc, Fidelity(Fidelity::Origin::DATASHEET)); } catch (const std::exception&) { d1 = true; }
    try { MAS::mas_to_cias(doc, Fidelity(Fidelity::Origin::MKF_MODEL)); } catch (const std::exception&) { d2 = true; }
    CHECK_MSG(d1, "DATASHEET origin without manufacturerInfo throws");
    CHECK_MSG(d2, "MKF_MODEL origin without spiceSubcircuit throws");
}

static const json& atom_dr(const json& leaf) {
    return leaf.at("components").at(0).at("data").at("inputs").at("designRequirements");
}

TEST_CASE("MAS mas_to_cias leakage forwarding (ABT #171)", "[mas]") {
    // The CIAS emitter derives K from the ATOM's leakageInductance — mas_to_cias must forward it.
    json doc = json::parse(R"({
        "magnetic": {},
        "inputs": { "designRequirements": {
            "magnetizingInductance": { "nominal": 1e-3 },
            "turnsRatios": [ { "nominal": 4.0 } ],
            "leakageInductance": [ { "nominal": 2e-6 } ] } }
    })");
    json leaf = MAS::mas_to_cias(doc, Fidelity(Fidelity::Origin::REQUIREMENTS));
    const json& dr = atom_dr(leaf);
    CHECK_MSG(dr.contains("leakageInductance"), "ideal: leakageInductance forwarded to the atom");
    CHECK_MSG(dr.at("leakageInductance").at(0).at("nominal") == 2e-6,
              "ideal: forwarded leakage value intact");
    CHECK_MSG(!dr.contains("coupling"), "ideal: no schema-illegal 'coupling' field on the atom");

    // Absent leakage -> field omitted (emitter renders its near-ideal capped K).
    json doc2 = json::parse(R"({
        "magnetic": {},
        "inputs": { "designRequirements": {
            "magnetizingInductance": { "nominal": 1e-3 },
            "turnsRatios": [ { "nominal": 4.0 } ] } }
    })");
    json leaf2 = MAS::mas_to_cias(doc2, Fidelity(Fidelity::Origin::REQUIREMENTS));
    CHECK_MSG(!atom_dr(leaf2).contains("leakageInductance"), "ideal: no leakage stated -> none fabricated");
}

TEST_CASE("MAS mas_to_cias DATASHEET origin (ABT #170)", "[mas]") {
    const Fidelity real(Fidelity::Origin::DATASHEET);

    // Transformer part: datasheet magnetizing L + stated ratio + leakage override the seed's numbers.
    json xfmr = json::parse(R"({
        "magnetic": { "manufacturerInfo": { "name": "ACME", "datasheetInfo": {
            "part": { "partNumber": "X-1" },
            "electrical": [ { "subtype": "transformer",
                              "inductance": { "nominal": 2e-3 },
                              "turnsRatios": [ { "nominal": 5.0 } ],
                              "leakageInductance": { "nominal": 8e-6 } } ] } } },
        "inputs": { "designRequirements": {
            "magnetizingInductance": { "nominal": 1e-3 },
            "turnsRatios": [ { "nominal": 4.0 } ] } }
    })");
    // ABT #3021 (Alf 2026-12-07, "assertions follow the new rule"; fixtures unchanged): at DATASHEET an unstated
    // winding resistance is not zero (proposal §12.2), so every entry below without dcResistances is refused,
    // DcResistanceMissing. The datasheet L / ratio / leakage / DCR path is checked on a real part (WE 7508110100)
    // in "MAS DATASHEET WE 7508110100 ...".
    // Was: lowered, 4 ports, L 2 mH (not the 1 mH seed), ratio 5 (not 4), leakage 8 uH forwarded.
    CHECK(refusal([&] { MAS::mas_to_cias(xfmr, real); }) == MAS::MasErrorReason::DcResistanceMissing);

    // Coupled inductor: one per-winding L, no stated ratios -> equal windings (ratio 1);
    // couplingCoefficient k converts to leakage via Llk = Lp*(1-k^2).
    json cpl = json::parse(R"({
        "magnetic": { "manufacturerInfo": { "name": "ACME", "datasheetInfo": {
            "part": { "partNumber": "X-2" },
            "electrical": [ { "subtype": "coupledInductor",
                              "inductance": { "nominal": 47e-6 },
                              "couplingCoefficient": 0.995 } ] } } },
        "inputs": { "designRequirements": {
            "magnetizingInductance": { "nominal": 47e-6 },
            "turnsRatios": [ { "nominal": 1.0 } ] } }
    })");
    // Was: lowered, L 47 uH, derived ratio 1, k = 0.995 -> Llk = Lp*(1-k^2).
    CHECK(refusal([&] { MAS::mas_to_cias(cpl, real); }) == MAS::MasErrorReason::DcResistanceMissing);

    // Single-winding inductor slot (no turnsRatios in the seed) realized by an `inductor` entry.
    json ind = json::parse(R"({
        "magnetic": { "manufacturerInfo": { "name": "ACME", "datasheetInfo": {
            "part": { "partNumber": "X-3" },
            "electrical": [ { "subtype": "inductor", "inductance": { "nominal": 100e-6 } } ] } } },
        "inputs": { "designRequirements": {
            "magnetizingInductance": { "nominal": 90e-6 } } }
    })");
    // Was: lowered, 2 terminals, L 100 uH from datasheetInfo.
    CHECK(refusal([&] { MAS::mas_to_cias(ind, real); }) == MAS::MasErrorReason::DcResistanceMissing);

    // Wrong-shape data throws: no qualifying entry, ratio-count mismatch, missing inductance.
    json cmcOnly = xfmr;
    cmcOnly["magnetic"]["manufacturerInfo"]["datasheetInfo"]["electrical"] =
        json::array({ json::parse(R"({ "subtype": "commonModeChoke" })") });
    CHECK_THROWS_MSG(MAS::mas_to_cias(cmcOnly, real), "no transformer/coupledInductor entry throws");

    json mismatch = xfmr;
    mismatch["magnetic"]["manufacturerInfo"]["datasheetInfo"]["electrical"][0]["turnsRatios"] =
        json::array({ json{{"nominal", 5.0}}, json{{"nominal", 2.0}} });
    CHECK_THROWS_MSG(MAS::mas_to_cias(mismatch, real), "ratio-count/wiring mismatch throws");

    // Two wiring configurations of one flyback transformer (750811248 as the Midcom workbook files it:
    // 40-turn primary, 10-turn secondary, 10-turn auxiliary). The circuit's winding count picks one.
    json flyback = xfmr;
    flyback["magnetic"]["manufacturerInfo"]["datasheetInfo"]["electrical"] = json::parse(R"([
        { "subtype": "transformer", "name": "all windings", "inductance": { "nominal": 3e-4 },
          "turnsRatios": [ { "nominal": 4.0 }, { "nominal": 4.0 } ], "leakageInductance": { "maximum": 6e-6 } },
        { "subtype": "transformer", "name": "auxiliary windings open", "inductance": { "nominal": 3e-4 },
          "turnsRatios": [ { "nominal": 4.0 } ], "leakageInductance": { "maximum": 6e-6 } } ])");
    // Was: lowered; the 1-secondary circuit bound the auxiliary-open wiring (1 ratio), the 2-secondary circuit the
    // all-windings wiring (2 ratios). Neither entry states dcResistances: refused once the wiring is selected.
    CHECK(refusal([&] { MAS::mas_to_cias(flyback, real); }) == MAS::MasErrorReason::DcResistanceMissing);
    json twoSec = flyback;
    twoSec["inputs"]["designRequirements"]["turnsRatios"] = json::array({ json{{"nominal", 4.0}}, json{{"nominal", 4.0}} });
    CHECK(refusal([&] { MAS::mas_to_cias(twoSec, real); }) == MAS::MasErrorReason::DcResistanceMissing);
    json threeSec = flyback;
    threeSec["inputs"]["designRequirements"]["turnsRatios"] =
        json::array({ json{{"nominal", 4.0}}, json{{"nominal", 4.0}}, json{{"nominal", 4.0}} });
    std::string why;
    try { MAS::mas_to_cias(threeSec, real); } catch (const std::exception& e) { why = e.what(); }
    CHECK_MSG(why.find("no wiring configuration") != std::string::npos,
              "no configuration with 3 secondaries names the mismatch, not ambiguity: " << why);

    json noL = xfmr;
    noL["magnetic"]["manufacturerInfo"]["datasheetInfo"]["electrical"][0].erase("inductance");
    CHECK_THROWS_MSG(MAS::mas_to_cias(noL, real), "missing inductance throws");
}

// WP0 A: every refusal of mas_to_cias carries a reason enum (and the field it names); the assertions are on
// the enum, never on the message text.
namespace {
// Non-aborting: a call that does not throw a MasConversionError fails its own CHECK and the test case goes on,
// so every refusal below is checked on its own.
template <class F>
std::optional<MAS::MasConversionError> expect_mas_error(F&& f) {
    try {
        f();
    } catch (const MAS::MasConversionError& e) {
        return e;
    } catch (const std::exception&) {
        return std::nullopt;   // an untyped refusal fails the CHECK on the reason, not the whole test case
    }
    return std::nullopt;
}
void check_reason(const std::optional<MAS::MasConversionError>& e, MAS::MasErrorReason reason,
                  const std::string& field) {
    CHECK(e.has_value());
    if (!e) return;
    CHECK(e->reason() == reason);
    CHECK(e->fields() == std::vector<std::string>{field});
}
} // namespace

TEST_CASE("MAS mas_to_cias refusals carry a reason enum", "[mas][typed]") {
    using R = MAS::MasErrorReason;
    const Fidelity real(Fidelity::Origin::DATASHEET);
    const json xfmr = json::parse(R"({
        "magnetic": { "manufacturerInfo": { "name": "ACME", "datasheetInfo": {
            "part": { "partNumber": "X-1" },
            "electrical": [ { "subtype": "transformer",
                              "inductance": { "nominal": 2e-3 },
                              "turnsRatios": [ { "nominal": 5.0 } ],
                              "leakageInductance": { "nominal": 8e-6 } } ] } } },
        "inputs": { "designRequirements": {
            "magnetizingInductance": { "nominal": 1e-3 },
            "turnsRatios": [ { "nominal": 4.0 } ] } }
    })");
    auto with_entry = [&](const std::function<void(json&)>& edit) {
        json d = xfmr;
        edit(d["magnetic"]["manufacturerInfo"]["datasheetInfo"]["electrical"][0]);
        return d;
    };

    json noSubtype = with_entry([](json& e) { e.erase("subtype"); });
    check_reason(expect_mas_error([&] { MAS::mas_to_cias(noSubtype, real); }), R::MissingField,
                 "manufacturerInfo.datasheetInfo.electrical.subtype");

    json noMfr = xfmr;
    noMfr["magnetic"] = json::object();
    check_reason(expect_mas_error([&] { MAS::mas_to_cias(noMfr, real); }), R::MissingField, "manufacturerInfo");

    json noDs = xfmr;
    noDs["magnetic"]["manufacturerInfo"].erase("datasheetInfo");
    check_reason(expect_mas_error([&] { MAS::mas_to_cias(noDs, real); }), R::MissingField,
                 "manufacturerInfo.datasheetInfo");

    json noElec = xfmr;
    noElec["magnetic"]["manufacturerInfo"]["datasheetInfo"]["electrical"] = json::array();
    check_reason(expect_mas_error([&] { MAS::mas_to_cias(noElec, real); }), R::MissingField,
                 "manufacturerInfo.datasheetInfo.electrical");

    json noL = with_entry([](json& e) { e.erase("inductance"); });
    check_reason(expect_mas_error([&] { MAS::mas_to_cias(noL, real); }), R::MissingField, "inductance");

    json twoRatios = with_entry([](json& e) {
        e["turnsRatios"] = json::array({json{{"nominal", 5.0}}, json{{"nominal", 2.0}}});
    });
    check_reason(expect_mas_error([&] { MAS::mas_to_cias(twoRatios, real); }), R::WindingMismatch, "turnsRatios");

    json noRatios = with_entry([](json& e) { e.erase("turnsRatios"); });
    check_reason(expect_mas_error([&] { MAS::mas_to_cias(noRatios, real); }), R::MissingField, "turnsRatios");

    json badK = with_entry([](json& e) { e.erase("leakageInductance"); e["couplingCoefficient"] = 1.5; });
    check_reason(expect_mas_error([&] { MAS::mas_to_cias(badK, real); }), R::LeakageInvalid, "couplingCoefficient");

    check_reason(expect_mas_error([&] { MAS::mas_to_cias(xfmr, Fidelity(Fidelity::Origin::MKF_MODEL)); }),
                 R::MissingField, "outputs.spiceSubcircuit");

    json noMag = xfmr;
    noMag.erase("magnetic");
    check_reason(expect_mas_error([&] { MAS::mas_to_cias(noMag, real); }), R::MissingField, "magnetic");
}

// ABT #3021 (WP0 A part 2): DATASHEET winding resistance and leakage on a real part. Würth Elektronik 7508110100
// (MID-OLPI flyback transformer) as TAS holds it (TAS/data/magnetics.ndjson, verbatim, 2026-12-07): L 2.64 mH,
// ratio 11.077, dcResistances 5.0 / 0.04 Ohm, leakage 50 uH max, provenance "valuesReadFromSource" from the WE
// datasheet https://www.we-online.com/components/products/datasheet/7508110100.pdf and the Midcom transformer
// selector. A bound catalogue record carries no inputs: its winding count is the circuit's wiring (1 secondary).
static const char* k7508110100 = R"JSON({"magnetic":{"manufacturerInfo":{"name":"Würth Elektronik","reference":"7508110100","status":"production","datasheetUrl":"https://www.we-online.com/components/products/datasheet/7508110100.pdf","family":"MID-OLPI","datasheetInfo":{"part":{"insulationGrade":"reinforced","numberOfWindings":2},"electrical":[{"subtype":"transformer","inductance":{"nominal":0.00264},"turnsRatios":[{"nominal":11.076923076923077}],"dcResistances":[{"nominal":5.0},{"nominal":0.04}],"leakageInductance":{"maximum":4.9999999999999996e-05},"saturationCurrentPeak":0.35000000000000003,"saturationCurrents":[{"percentInductanceDrop":20.0,"current":0.35000000000000003}],"insulationTestVoltageAC":4500,"ratedVoltageAC":282}],"mechanical":{"mounting":"tht","length":{"nominal":0.02032},"width":{"nominal":0.02438},"height":{"nominal":0.016}},"provenance":[{"source":"manufacturerDatabase","sourceName":"Würth Elektronik Midcom Smart Transformer Selector","retrievedDate":"2026-09-13","verification":"valuesReadFromSource","verificationDate":"2026-09-13","fields":["electrical.inductance","electrical.leakageInductance","electrical.dcResistances","electrical.insulationTestVoltageAC","electrical.ratedVoltageAC","part.insulationGrade","mechanical"]},{"source":"derived","retrievedDate":"2026-09-13","fields":["electrical.turnsRatios","electrical.dcResistances","electrical.name","part.numberOfWindings"],"derivation":"windings from the transformer selector winding sections"},{"source":"manufacturerDatasheet","sourceUrl":"https://www.we-online.com/components/products/datasheet/7508110100.pdf","retrievedDate":"2026-09-13","verification":"valuesReadFromSource","verificationDate":"2026-09-13","verificationMethod":"ISAT at |dL/L| < 20 %","fields":["electrical.saturationCurrentPeak","electrical.saturationCurrents"]},{"source":"manufacturerDatasheet","sourceUrl":"https://www.we-online.com/components/products/datasheet/7508110100.pdf","retrievedDate":"2026-09-13","verification":"valuesReadFromSource","verificationDate":"2026-09-13","fields":["electrical.inductance","electrical.leakageInductance","electrical.dcResistances"]},{"source":"manufacturerDatabase","sourceName":"Würth Elektronik database","sourceUrl":"https://www.we-online.com/components/products/datasheet/7508110100.pdf","retrievedDate":"2026-08-01","retracted":true,"retractionReason":"superseded by Würth Elektronik Midcom Smart Transformer Selector"}]}}}})JSON";

TEST_CASE("MAS DATASHEET WE 7508110100 -> L + ratio + leakage + one series R per winding", "[mas][wp0a2]") {
    const Fidelity real(Fidelity::Origin::DATASHEET);
    const json rec = json::parse(k7508110100);
    json leaf = MAS::mas_to_cias(rec, real, "T1", 1);
    CHECK(leaf.at("ports").size() == 4);
    REQUIRE(leaf.at("components").size() == 3);   // T + Rpri + Rsec1
    const json& dr = atom_dr(leaf);
    CHECK(dr.at("magnetizingInductance").at("nominal") == 0.00264);
    CHECK(dr.at("turnsRatios").at(0).at("nominal") == 11.076923076923077);
    CHECK(dr.at("leakageInductance").at(0).at("nominal") == 4.9999999999999996e-05);   // the stated maximum
    auto r_of = [&](const char* n) {
        for (const auto& c : leaf.at("components"))
            if (c.at("name") == n) return c.at("data").at("inputs").at("designRequirements").at("resistance")
                                          .at("nominal").get<double>();
        return -1.0;
    };
    CHECK(r_of("Rpri") == 5.0);
    CHECK(r_of("Rsec1") == 0.04);
}

TEST_CASE("MAS DATASHEET DCR / leakage refusals carry a reason enum", "[mas][wp0a2][typed]") {
    // TEST INPUTS on the 7508110100 record: one field removed each.
    const Fidelity real(Fidelity::Origin::DATASHEET);
    auto without = [](const char* key) {
        json d = json::parse(k7508110100);
        d["magnetic"]["manufacturerInfo"]["datasheetInfo"]["electrical"][0].erase(key);
        return d;
    };
    auto fields = [&](const json& d) -> std::optional<std::vector<std::string>> {
        try { MAS::mas_to_cias(d, real, "T1", 1); } catch (const MAS::MasConversionError& e) { return e.fields(); }
        catch (const std::exception&) {}
        return std::nullopt;
    };
    const json noDcr = without("dcResistances");
    CHECK(refusal([&] { MAS::mas_to_cias(noDcr, real, "T1", 1); }) == MAS::MasErrorReason::DcResistanceMissing);
    CHECK(fields(noDcr) == std::vector<std::string>{"dcResistances"});
    const json noLeak = without("leakageInductance");
    CHECK(refusal([&] { MAS::mas_to_cias(noLeak, real, "T1", 1); }) == MAS::MasErrorReason::LeakageMissing);
    CHECK(fields(noLeak) == std::vector<std::string>{"leakageInductance"});
    // REQUIREMENTS is unchanged: no leakage stated -> the field is omitted (k = 1, proposal §5.2), no DCR.
    json seed = json::parse(R"({ "magnetic": {}, "inputs": { "designRequirements": {
        "magnetizingInductance": { "nominal": 1e-3 }, "turnsRatios": [ { "nominal": 4.0 } ] } } })");
    json ideal = MAS::mas_to_cias(seed, Fidelity(Fidelity::Origin::REQUIREMENTS));
    CHECK(ideal.at("components").size() == 1);
    CHECK_FALSE(atom_dr(ideal).contains("leakageInductance"));
}
