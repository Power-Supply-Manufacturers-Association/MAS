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

// ABT #3021 (WP0 A part 2): a one-winding inductor states its winding resistance as the single `dcResistance` (MAS
// schemas/magnetic.json, magneticDatasheetInductorElectrical; `dcResistances` exists only on the multi-winding
// subtypes). Würth Elektronik 74438356010 (WE-MAPI, 1.0 uH) as TAS holds it: TAS/data/magnetics.ndjson, the line
// with "reference":"74438356010", copied verbatim 2026-12-07 (grep on the part number). dcResistance nominal
// 12 mOhm, maximum 15 mOhm; provenance in the record: WE REDEXPERT product list (fields electrical.dcResistance,
// electrical.inductance, valuesReadFromSource 2026-10-17) and the WE datasheet
// https://www.we-online.com/components/products/datasheet/74438356010.pdf.
static const char* k74438356010 =
    R"JSON({"magnetic":{"manufacturerInfo":{"name":"Würth Elektronik","reference":"74438356010","status":"production","family":"WE-MAPI","datasheetUrl":"https://www.we-online.com/components/products/datasheet/74438356010.pdf","datasheetInfo":{"part":{"description":"WE-MAPI 4020 1.0uH Metal Alloy Power Inductor","caseCode":"4020","material":"Metal Alloy (Iron)","windingStyle":"round","shielded":true},"electrical":[{"subtype":"inductor","inductance":{"nominal":1e-06,"minimum":8e-07,"maximum":1.2e-06},"dcResistance":{"maximum":0.015,"nominal":0.012},"saturationCurrentPeak":5.3,"selfResonantFrequency":55000000.0,"ratedCurrents":[10.1],"saturationCurrents":[{"percentInductanceDrop":10,"current":5.3},{"percentInductanceDrop":20.0,"current":11.5}],"inductancePoints":[{"inductance":1e-06,"current":0,"temperature":20},{"inductance":9.964e-07,"current":1.75,"temperature":20},{"inductance":9.126e-07,"current":4.87,"temperature":20},{"inductance":7.893e-07,"current":8.88,"temperature":20},{"inductance":6e-07,"current":14.3,"temperature":20}],"impedancePoints":[{"impedance":{"magnitude":0.0646},"frequency":10000.0},{"impedance":{"magnitude":0.0657},"frequency":10200.0},{"impedance":{"magnitude":0.0668},"frequency":10400.0},{"impedance":{"magnitude":0.0679},"frequency":10500.0},{"impedance":{"magnitude":0.069},"frequency":10700.0},{"impedance":{"magnitude":0.0702},"frequency":10900.0},{"impedance":{"magnitude":0.0714},"frequency":11100.0},{"impedance":{"magnitude":0.0726},"frequency":11300.0},{"impedance":{"magnitude":0.0738},"frequency":11500.0},{"impedance":{"magnitude":0.0751},"frequency":11700.0},{"impedance":{"magnitude":0.0763},"frequency":11900.0},{"impedance":{"magnitude":0.0776},"frequency":12100.0},{"impedance":{"magnitude":0.0789},"frequency":12300.0},{"impedance":{"magnitude":0.0803},"frequency":12500.0},{"impedance":{"magnitude":0.0816},"frequency":12700.0},{"impedance":{"magnitude":0.083},"frequency":12900.0},{"impedance":{"magnitude":0.0844},"frequency":13200.0},{"impedance":{"magnitude":0.0859},"frequency":13400.0},{"impedance":{"magnitude":0.0873},"frequency":13600.0},{"impedance":{"magnitude":0.0888},"frequency":13900.0},{"impedance":{"magnitude":0.0903},"frequency":14100.0},{"impedance":{"magnitude":0.0919},"frequency":14400.0},{"impedance":{"magnitude":0.0934},"frequency":14600.0},{"impedance":{"magnitude":0.095},"frequency":14900.0},{"impedance":{"magnitude":0.0967},"frequency":15100.0},{"impedance":{"magnitude":0.0983},"frequency":15400.0},{"impedance":{"magnitude":0.1},"frequency":15600.0},{"impedance":{"magnitude":0.102},"frequency":15900.0},{"impedance":{"magnitude":0.103},"frequency":16200.0},{"impedance":{"magnitude":0.105},"frequency":16500.0},{"impedance":{"magnitude":0.107},"frequency":16800.0},{"impedance":{"magnitude":0.109},"frequency":17000.0},{"impedance":{"magnitude":0.111},"frequency":17300.0},{"impedance":{"magnitude":0.113},"frequency":17600.0},{"impedance":{"magnitude":0.115},"frequency":18000.0},{"impedance":{"magnitude":0.117},"frequency":18300.0},{"impedance":{"magnitude":0.119},"frequency":18600.0},{"impedance":{"magnitude":0.121},"frequency":18900.0},{"impedance":{"magnitude":0.123},"frequency":19200.0},{"impedance":{"magnitude":0.125},"frequency":19600.0},{"impedance":{"magnitude":0.127},"frequency":19900.0},{"impedance":{"magnitude":0.129},"frequency":20300.0},{"impedance":{"magnitude":0.131},"frequency":20600.0},{"impedance":{"magnitude":0.134},"frequency":21000.0},{"impedance":{"magnitude":0.136},"frequency":21300.0},{"impedance":{"magnitude":0.138},"frequency":21700.0},{"impedance":{"magnitude":0.141},"frequency":22100.0},{"impedance":{"magnitude":0.143},"frequency":22500.0},{"impedance":{"magnitude":0.145},"frequency":22800.0},{"impedance":{"magnitude":0.148},"frequency":23200.0},{"impedance":{"magnitude":0.151},"frequency":23600.0},{"impedance":{"magnitude":0.153},"frequency":24100.0},{"impedance":{"magnitude":0.156},"frequency":24500.0},{"impedance":{"magnitude":0.158},"frequency":24900.0},{"impedance":{"magnitude":0.161},"frequency":25300.0},{"impedance":{"magnitude":0.164},"frequency":25800.0},{"impedance":{"magnitude":0.167},"frequency":26200.0},{"impedance":{"magnitude":0.17},"frequency":26700.0},{"impedance":{"magnitude":0.173},"frequency":27100.0},{"impedance":{"magnitude":0.176},"frequency":27600.0},{"impedance":{"magnitude":0.179},"frequency":28100.0},{"impedance":{"magnitude":0.182},"frequency":28600.0},{"impedance":{"magnitude":0.185},"frequency":29100.0},{"impedance":{"magnitude":0.188},"frequency":29600.0},{"impedance":{"magnitude":0.191},"frequency":30100.0},{"impedance":{"magnitude":0.195},"frequency":30600.0},{"impedance":{"magnitude":0.198},"frequency":31100.0},{"impedance":{"magnitude":0.201},"frequency":31700.0},{"impedance":{"magnitude":0.205},"frequency":32200.0},{"impedance":{"magnitude":0.208},"frequency":32800.0},{"impedance":{"magnitude":0.212},"frequency":33400.0},{"impedance":{"magnitude":0.216},"frequency":33900.0},{"impedance":{"magnitude":0.219},"frequency":34500.0},{"impedance":{"magnitude":0.223},"frequency":35100.0},{"impedance":{"magnitude":0.227},"frequency":35700.0},{"impedance":{"magnitude":0.231},"frequency":36400.0},{"impedance":{"magnitude":0.235},"frequency":37000.0},{"impedance":{"magnitude":0.239},"frequency":37600.0},{"impedance":{"magnitude":0.243},"frequency":38300.0},{"impedance":{"magnitude":0.247},"frequency":38900.0},{"impedance":{"magnitude":0.252},"frequency":39600.0},{"impedance":{"magnitude":0.256},"frequency":40300.0},{"impedance":{"magnitude":0.261},"frequency":41000.0},{"impedance":{"magnitude":0.265},"frequency":41700.0},{"impedance":{"magnitude":0.27},"frequency":42400.0},{"impedance":{"magnitude":0.274},"frequency":43200.0},{"impedance":{"magnitude":0.279},"frequency":43900.0},{"impedance":{"magnitude":0.284},"frequency":44700.0},{"impedance":{"magnitude":0.289},"frequency":45500.0},{"impedance":{"magnitude":0.294},"frequency":46300.0},{"impedance":{"magnitude":0.299},"frequency":47100.0},{"impedance":{"magnitude":0.304},"frequency":47900.0},{"impedance":{"magnitude":0.309},"frequency":48700.0},{"impedance":{"magnitude":0.315},"frequency":49600.0},{"impedance":{"magnitude":0.32},"frequency":50400.0},{"impedance":{"magnitude":0.326},"frequency":51300.0},{"impedance":{"magnitude":0.331},"frequency":52200.0},{"impedance":{"magnitude":0.337},"frequency":53100.0},{"impedance":{"magnitude":0.343},"frequency":54000.0},{"impedance":{"magnitude":0.349},"frequency":54900.0},{"impedance":{"magnitude":0.355},"frequency":55900.0},{"impedance":{"magnitude":0.361},"frequency":56900.0},{"impedance":{"magnitude":0.367},"frequency":57900.0},{"impedance":{"magnitude":0.374},"frequency":58900.0},{"impedance":{"magnitude":0.38},"frequency":59900.0},{"impedance":{"magnitude":0.387},"frequency":60900.0},{"impedance":{"magnitude":0.394},"frequency":62000.0},{"impedance":{"magnitude":0.4},"frequency":63100.0},{"impedance":{"magnitude":0.407},"frequency":64200.0},{"impedance":{"magnitude":0.414},"frequency":65300.0},{"impedance":{"magnitude":0.422},"frequency":66400.0},{"impedance":{"magnitude":0.429},"frequency":67600.0},{"impedance":{"magnitude":0.436},"frequency":68700.0},{"impedance":{"magnitude":0.444},"frequency":69900.0},{"impedance":{"magnitude":0.452},"frequency":71100.0},{"impedance":{"magnitude":0.459},"frequency":72400.0},{"impedance":{"magnitude":0.467},"frequency":73600.0},{"impedance":{"magnitude":0.475},"frequency":74900.0},{"impedance":{"magnitude":0.484},"frequency":76200.0},{"impedance":{"magnitude":0.492},"frequency":77500.0},{"impedance":{"magnitude":0.501},"frequency":78900.0},{"impedance":{"magnitude":0.509},"frequency":80200.0},{"impedance":{"magnitude":0.518},"frequency":81600.0},{"impedance":{"magnitude":0.527},"frequency":83100.0},{"impedance":{"magnitude":0.536},"frequency":84500.0},{"impedance":{"magnitude":0.546},"frequency":86000.0},{"impedance":{"magnitude":0.555},"frequency":87500.0},{"impedance":{"magnitude":0.565},"frequency":89000.0},{"impedance":{"magnitude":0.575},"frequency":90500.0},{"impedance":{"magnitude":0.584},"frequency":92100.0},{"impedance":{"magnitude":0.595},"frequency":93700.0},{"impedance":{"magnitude":0.605},"frequency":95300.0},{"impedance":{"magnitude":0.615},"frequency":97000.0},{"impedance":{"magnitude":0.626},"frequency":98600.0},{"impedance":{"magnitude":0.637},"frequency":100000.0},{"impedance":{"magnitude":0.648},"frequency":102000.0},{"impedance":{"magnitude":0.659},"frequency":104000.0},{"impedance":{"magnitude":0.671},"frequency":106000.0},{"impedance":{"magnitude":0.682},"frequency":108000.0},{"impedance":{"magnitude":0.694},"frequency":109000.0},{"impedance":{"magnitude":0.706},"frequency":111000.0},{"impedance":{"magnitude":0.719},"frequency":113000.0},{"impedance":{"magnitude":0.731},"frequency":115000.0},{"impedance":{"magnitude":0.744},"frequency":117000.0},{"impedance":{"magnitude":0.757},"frequency":119000.0},{"impedance":{"magnitude":0.77},"frequency":121000.0},{"impedance":{"magnitude":0.783},"frequency":123000.0},{"impedance":{"magnitude":0.797},"frequency":126000.0},{"impedance":{"magnitude":0.811},"frequency":128000.0},{"impedance":{"magnitude":0.825},"frequency":130000.0},{"impedance":{"magnitude":0.839},"frequency":132000.0},{"impedance":{"magnitude":0.853},"frequency":134000.0},{"impedance":{"magnitude":0.868},"frequency":137000.0},{"impedance":{"magnitude":0.883},"frequency":139000.0},{"impedance":{"magnitude":0.899},"frequency":142000.0},{"impedance":{"magnitude":0.914},"frequency":144000.0},{"impedance":{"magnitude":0.93},"frequency":147000.0},{"impedance":{"magnitude":0.946},"frequency":149000.0},{"impedance":{"magnitude":0.963},"frequency":152000.0},{"impedance":{"magnitude":0.979},"frequency":154000.0},{"impedance":{"magnitude":0.996},"frequency":157000.0},{"impedance":{"magnitude":1.01},"frequency":160000.0},{"impedance":{"magnitude":1.03},"frequency":162000.0},{"impedance":{"magnitude":1.05},"frequency":165000.0},{"impedance":{"magnitude":1.07},"frequency":168000.0},{"impedance":{"magnitude":1.09},"frequency":171000.0},{"impedance":{"magnitude":1.1},"frequency":174000.0},{"impedance":{"magnitude":1.12},"frequency":177000.0},{"impedance":{"magnitude":1.14},"frequency":180000.0},{"impedance":{"magnitude":1.16},"frequency":183000.0},{"impedance":{"magnitude":1.18},"frequency":186000.0},{"impedance":{"magnitude":1.2},"frequency":190000.0},{"impedance":{"magnitude":1.22},"frequency":193000.0},{"impedance":{"magnitude":1.25},"frequency":196000.0},{"impedance":{"magnitude":1.27},"frequency":200000.0},{"impedance":{"magnitude":1.29},"frequency":203000.0},{"impedance":{"magnitude":1.31},"frequency":207000.0},{"impedance":{"magnitude":1.34},"frequency":210000.0},{"impedance":{"magnitude":1.36},"frequency":214000.0},{"impedance":{"magnitude":1.38},"frequency":218000.0},{"impedance":{"magnitude":1.41},"frequency":222000.0},{"impedance":{"magnitude":1.43},"frequency":225000.0},{"impedance":{"magnitude":1.45},"frequency":229000.0},{"impedance":{"magnitude":1.48},"frequency":233000.0},{"impedance":{"magnitude":1.51},"frequency":237000.0},{"impedance":{"magnitude":1.53},"frequency":241000.0},{"impedance":{"magnitude":1.56},"frequency":246000.0},{"impedance":{"magnitude":1.59},"frequency":250000.0},{"impedance":{"magnitude":1.61},"frequency":254000.0},{"impedance":{"magnitude":1.64},"frequency":259000.0},{"impedance":{"magnitude":1.67},"frequency":263000.0},{"impedance":{"magnitude":1.7},"frequency":268000.0},{"impedance":{"magnitude":1.73},"frequency":272000.0},{"impedance":{"magnitude":1.76},"frequency":277000.0},{"impedance":{"magnitude":1.79},"frequency":282000.0},{"impedance":{"magnitude":1.82},"frequency":287000.0},{"impedance":{"magnitude":1.85},"frequency":292000.0},{"impedance":{"magnitude":1.88},"frequency":297000.0},{"impedance":{"magnitude":1.92},"frequency":302000.0},{"impedance":{"magnitude":1.95},"frequency":307000.0},{"impedance":{"magnitude":1.98},"frequency":313000.0},{"impedance":{"magnitude":2.02},"frequency":318000.0},{)JSON"
    R"JSON("impedance":{"magnitude":2.05},"frequency":323000.0},{"impedance":{"magnitude":2.09},"frequency":329000.0},{"impedance":{"magnitude":2.12},"frequency":335000.0},{"impedance":{"magnitude":2.16},"frequency":341000.0},{"impedance":{"magnitude":2.2},"frequency":347000.0},{"impedance":{"magnitude":2.24},"frequency":353000.0},{"impedance":{"magnitude":2.28},"frequency":359000.0},{"impedance":{"magnitude":2.32},"frequency":365000.0},{"impedance":{"magnitude":2.36},"frequency":371000.0},{"impedance":{"magnitude":2.4},"frequency":378000.0},{"impedance":{"magnitude":2.44},"frequency":384000.0},{"impedance":{"magnitude":2.48},"frequency":391000.0},{"impedance":{"magnitude":2.52},"frequency":398000.0},{"impedance":{"magnitude":2.57},"frequency":405000.0},{"impedance":{"magnitude":2.61},"frequency":412000.0},{"impedance":{"magnitude":2.66},"frequency":419000.0},{"impedance":{"magnitude":2.7},"frequency":426000.0},{"impedance":{"magnitude":2.75},"frequency":433000.0},{"impedance":{"magnitude":2.8},"frequency":441000.0},{"impedance":{"magnitude":2.85},"frequency":449000.0},{"impedance":{"magnitude":2.9},"frequency":456000.0},{"impedance":{"magnitude":2.95},"frequency":464000.0},{"impedance":{"magnitude":3},"frequency":472000.0},{"impedance":{"magnitude":3.05},"frequency":481000.0},{"impedance":{"magnitude":3.1},"frequency":489000.0},{"impedance":{"magnitude":3.16},"frequency":497000.0},{"impedance":{"magnitude":3.21},"frequency":506000.0},{"impedance":{"magnitude":3.27},"frequency":515000.0},{"impedance":{"magnitude":3.32},"frequency":524000.0},{"impedance":{"magnitude":3.38},"frequency":533000.0},{"impedance":{"magnitude":3.44},"frequency":542000.0},{"impedance":{"magnitude":3.5},"frequency":551000.0},{"impedance":{"magnitude":3.56},"frequency":561000.0},{"impedance":{"magnitude":3.62},"frequency":571000.0},{"impedance":{"magnitude":3.69},"frequency":581000.0},{"impedance":{"magnitude":3.75},"frequency":591000.0},{"impedance":{"magnitude":3.81},"frequency":601000.0},{"impedance":{"magnitude":3.88},"frequency":611000.0},{"impedance":{"magnitude":3.95},"frequency":622000.0},{"impedance":{"magnitude":4.02},"frequency":633000.0},{"impedance":{"magnitude":4.09},"frequency":644000.0},{"impedance":{"magnitude":4.16},"frequency":655000.0},{"impedance":{"magnitude":4.23},"frequency":666000.0},{"impedance":{"magnitude":4.3},"frequency":678000.0},{"impedance":{"magnitude":4.38},"frequency":690000.0},{"impedance":{"magnitude":4.45},"frequency":702000.0},{"impedance":{"magnitude":4.53},"frequency":714000.0},{"impedance":{"magnitude":4.61},"frequency":726000.0},{"impedance":{"magnitude":4.69},"frequency":739000.0},{"impedance":{"magnitude":4.77},"frequency":752000.0},{"impedance":{"magnitude":4.85},"frequency":765000.0},{"impedance":{"magnitude":4.94},"frequency":778000.0},{"impedance":{"magnitude":5.02},"frequency":792000.0},{"impedance":{"magnitude":5.11},"frequency":805000.0},{"impedance":{"magnitude":5.2},"frequency":819000.0},{"impedance":{"magnitude":5.29},"frequency":833000.0},{"impedance":{"magnitude":5.38},"frequency":848000.0},{"impedance":{"magnitude":5.48},"frequency":863000.0},{"impedance":{"magnitude":5.57},"frequency":878000.0},{"impedance":{"magnitude":5.67},"frequency":893000.0},{"impedance":{"magnitude":5.77},"frequency":908000.0},{"impedance":{"magnitude":5.87},"frequency":924000.0},{"impedance":{"magnitude":5.97},"frequency":940000.0},{"impedance":{"magnitude":6.07},"frequency":957000.0},{"impedance":{"magnitude":6.18},"frequency":973000.0},{"impedance":{"magnitude":6.28},"frequency":990000.0},{"impedance":{"magnitude":6.39},"frequency":1010000.0},{"impedance":{"magnitude":6.5},"frequency":1020000.0},{"impedance":{"magnitude":6.62},"frequency":1040000.0},{"impedance":{"magnitude":6.73},"frequency":1060000.0},{"impedance":{"magnitude":6.85},"frequency":1080000.0},{"impedance":{"magnitude":6.97},"frequency":1100000.0},{"impedance":{"magnitude":7.09},"frequency":1120000.0},{"impedance":{"magnitude":7.21},"frequency":1140000.0},{"impedance":{"magnitude":7.34},"frequency":1160000.0},{"impedance":{"magnitude":7.47},"frequency":1180000.0},{"impedance":{"magnitude":7.6},"frequency":1200000.0},{"impedance":{"magnitude":7.73},"frequency":1220000.0},{"impedance":{"magnitude":7.86},"frequency":1240000.0},{"impedance":{"magnitude":8},"frequency":1260000.0},{"impedance":{"magnitude":8.14},"frequency":1280000.0},{"impedance":{"magnitude":8.28},"frequency":1300000.0},{"impedance":{"magnitude":8.42},"frequency":1330000.0},{"impedance":{"magnitude":8.57},"frequency":1350000.0},{"impedance":{"magnitude":8.72},"frequency":1370000.0},{"impedance":{"magnitude":8.87},"frequency":1400000.0},{"impedance":{"magnitude":9.02},"frequency":1420000.0},{"impedance":{"magnitude":9.18},"frequency":1450000.0},{"impedance":{"magnitude":9.34},"frequency":1470000.0},{"impedance":{"magnitude":9.5},"frequency":1500000.0},{"impedance":{"magnitude":9.67},"frequency":1520000.0},{"impedance":{"magnitude":9.84},"frequency":1550000.0},{"impedance":{"magnitude":10},"frequency":1580000.0},{"impedance":{"magnitude":10.2},"frequency":1600000.0},{"impedance":{"magnitude":10.4},"frequency":1630000.0},{"impedance":{"magnitude":10.5},"frequency":1660000.0},{"impedance":{"magnitude":10.7},"frequency":1690000.0},{"impedance":{"magnitude":10.9},"frequency":1720000.0},{"impedance":{"magnitude":11.1},"frequency":1750000.0},{"impedance":{"magnitude":11.3},"frequency":1780000.0},{"impedance":{"magnitude":11.5},"frequency":1810000.0},{"impedance":{"magnitude":11.7},"frequency":1840000.0},{"impedance":{"magnitude":11.9},"frequency":1870000.0},{"impedance":{"magnitude":12.1},"frequency":1900000.0},{"impedance":{"magnitude":12.3},"frequency":1940000.0},{"impedance":{"magnitude":12.5},"frequency":1970000.0},{"impedance":{"magnitude":12.7},"frequency":2000000.0},{"impedance":{"magnitude":13},"frequency":2040000.0},{"impedance":{"magnitude":13.2},"frequency":2080000.0},{"impedance":{"magnitude":13.4},"frequency":2110000.0},{"impedance":{"magnitude":13.7},"frequency":2150000.0},{"impedance":{"magnitude":13.9},"frequency":2190000.0},{"impedance":{"magnitude":14.1},"frequency":2220000.0},{"impedance":{"magnitude":14.4},"frequency":2260000.0},{"impedance":{"magnitude":14.6},"frequency":2300000.0},{"impedance":{"magnitude":14.9},"frequency":2340000.0},{"impedance":{"magnitude":15.1},"frequency":2380000.0},{"impedance":{"magnitude":15.4},"frequency":2420000.0},{"impedance":{"magnitude":15.7},"frequency":2460000.0},{"impedance":{"magnitude":15.9},"frequency":2510000.0},{"impedance":{"magnitude":16.2},"frequency":2550000.0},{"impedance":{"magnitude":16.5},"frequency":2600000.0},{"impedance":{"magnitude":16.8},"frequency":2640000.0},{"impedance":{"magnitude":17.1},"frequency":2690000.0},{"impedance":{"magnitude":17.4},"frequency":2730000.0},{"impedance":{"magnitude":17.7},"frequency":2780000.0},{"impedance":{"magnitude":18},"frequency":2830000.0},{"impedance":{"magnitude":18.3},"frequency":2880000.0},{"impedance":{"magnitude":18.6},"frequency":2930000.0},{"impedance":{"magnitude":19},"frequency":2980000.0},{"impedance":{"magnitude":19.3},"frequency":3030000.0},{"impedance":{"magnitude":19.6},"frequency":3080000.0},{"impedance":{"magnitude":20},"frequency":3140000.0},{"impedance":{"magnitude":20.3},"frequency":3190000.0},{"impedance":{"magnitude":20.7},"frequency":3250000.0},{"impedance":{"magnitude":21},"frequency":3300000.0},{"impedance":{"magnitude":21.4},"frequency":3360000.0},{"impedance":{"magnitude":21.8},"frequency":3420000.0},{"impedance":{"magnitude":22.2},"frequency":3480000.0},{"impedance":{"magnitude":22.5},"frequency":3540000.0},{"impedance":{"magnitude":22.9},"frequency":3600000.0},{"impedance":{"magnitude":23.3},"frequency":3660000.0},{"impedance":{"magnitude":23.7},"frequency":3730000.0},{"impedance":{"magnitude":24.2},"frequency":3790000.0},{"impedance":{"magnitude":24.6},"frequency":3860000.0},{"impedance":{"magnitude":25},"frequency":3920000.0},{"impedance":{"magnitude":25.5},"frequency":3990000.0},{"impedance":{"magnitude":25.9},"frequency":4060000.0},{"impedance":{"magnitude":26.4},"frequency":4130000.0},{"impedance":{"magnitude":26.8},"frequency":4200000.0},{"impedance":{"magnitude":27.3},"frequency":4280000.0},{"impedance":{"magnitude":27.8},"frequency":4350000.0},{"impedance":{"magnitude":28.3},"frequency":4420000.0},{"impedance":{"magnitude":28.8},"frequency":4500000.0},{"impedance":{"magnitude":29.3},"frequency":4580000.0},{"impedance":{"magnitude":29.8},"frequency":4660000.0},{"impedance":{"magnitude":30.3},"frequency":4740000.0},{"impedance":{"magnitude":30.8},"frequency":4820000.0},{"impedance":{"magnitude":31.4},"frequency":4910000.0},{"impedance":{"magnitude":31.9},"frequency":4990000.0},{"impedance":{"magnitude":32.5},"frequency":5080000.0},{"impedance":{"magnitude":33.1},"frequency":5170000.0},{"impedance":{"magnitude":33.7},"frequency":5260000.0},{"impedance":{"magnitude":34.2},"frequency":5350000.0},{"impedance":{"magnitude":34.9},"frequency":5440000.0},{"impedance":{"magnitude":35.5},"frequency":5530000.0},{"impedance":{"magnitude":36.1},"frequency":5630000.0},{"impedance":{"magnitude":36.7},"frequency":5730000.0},{"impedance":{"magnitude":37.4},"frequency":5830000.0},{"impedance":{"magnitude":38.1},"frequency":5930000.0},{"impedance":{"magnitude":38.7},"frequency":6030000.0},{"impedance":{"magnitude":39.4},"frequency":6140000.0},{"impedance":{"magnitude":40.1},"frequency":6240000.0},{"impedance":{"magnitude":40.8},"frequency":6350000.0},{"impedance":{"magnitude":41.6},"frequency":6460000.0},{"impedance":{"magnitude":42.3},"frequency":6570000.0},{"impedance":{"magnitude":43.1},"frequency":6690000.0},{"impedance":{"magnitude":43.8},"frequency":6800000.0},{"impedance":{"magnitude":44.6},"frequency":6920000.0},{"impedance":{"magnitude":45.4},"frequency":7040000.0},{"impedance":{"magnitude":46.2},"frequency":7160000.0},{"impedance":{"magnitude":47.1},"frequency":7290000.0},{"impedance":{"magnitude":47.9},"frequency":7420000.0},{"impedance":{"magnitude":48.8},"frequency":7540000.0},{"impedance":{"magnitude":49.6},"frequency":7680000.0},{"impedance":{"magnitude":50.5},"frequency":7810000.0},{"impedance":{"magnitude":51.5},"frequency":7940000.0},{"impedance":{"magnitude":52.4},"frequency":8080000.0},{"impedance":{"magnitude":53.3},"frequency":8220000.0},{"impedance":{"magnitude":54.3},"frequency":8360000.0},{"impedance":{"magnitude":55.3},"frequency":8510000.0},{"impedance":{"magnitude":56.3},"frequency":8660000.0},{"impedance":{"magnitude":57.3},"frequency":8810000.0},{"impedance":{"magnitude":58.4},"frequency":8960000.0},{"impedance":{"magnitude":59.4},"frequency":9120000.0},{"impedance":{"magnitude":60.5},"frequency":9270000.0},{"impedance":{"magnitude":61.6},"frequency":9440000.0},{"impedance":{"magnitude":62.8},"frequency":9600000.0},{"impedance":{"magnitude":63.9},"frequency":9770000.0},{"impedance":{"magnitude":65.1},"frequency":9940000.0},{"impedance":{"magnitude":66.3},"frequency":10100000.0},{"impedance":{"magnitude":67.5},"frequency":10300000.0},{"impedance":{"magnitude":68.8},"frequency":10500000.0},{"impedance":{"magnitude":70.1},"frequency":10600000.0},{"impedance":{"magnitude":71.4},"frequency":10800000.0},{"impedance":{"magnitude":72.7},"frequency":11000000.0},{"impedance":{"magnitude":74.1},"frequency":11200000.0},{"impedance":{"magnitude":75.5},"frequency":11400000.0},{"impedance":{"magnitude":76.9},"frequency":11600000.0},{"impedance":{"magnitude":78.4},"frequency":11800000.0},{"impedance":{"magnitude":79.9},"frequency":12000000.0},{"impedance":{"magnitude":81.4},"frequency":12200000.0},{"impedance":{"magnitude":83},"frequency":12400000.0},{"impedance":{"magnitude":84.5},"frequency":12600000.0},{"impedance":{"magnitude":86.2},"frequency":12900000.0},{"impedance":{"magnitude":87.8},"frequency":13100000.0},{"impedance":{"magnitude":89.6},"frequency":13300000.0},{"impedance":{"magnitude":91.3},"frequency":13500000.0},{"impedance":{"magnitude":93.1},"frequency":13800000.0},{"impedance":{"magnitude":94.9},"freq)JSON"
    R"JSON(uency":14000000.0},{"impedance":{"magnitude":96.8},"frequency":14300000.0},{"impedance":{"magnitude":98.7},"frequency":14500000.0},{"impedance":{"magnitude":101},"frequency":14800000.0},{"impedance":{"magnitude":103},"frequency":15000000.0},{"impedance":{"magnitude":105},"frequency":15300000.0},{"impedance":{"magnitude":107},"frequency":15500000.0},{"impedance":{"magnitude":109},"frequency":15800000.0},{"impedance":{"magnitude":111},"frequency":16100000.0},{"impedance":{"magnitude":114},"frequency":16400000.0},{"impedance":{"magnitude":116},"frequency":16700000.0},{"impedance":{"magnitude":118},"frequency":16900000.0},{"impedance":{"magnitude":121},"frequency":17200000.0},{"impedance":{"magnitude":123},"frequency":17500000.0},{"impedance":{"magnitude":126},"frequency":17800000.0},{"impedance":{"magnitude":129},"frequency":18100000.0},{"impedance":{"magnitude":131},"frequency":18500000.0},{"impedance":{"magnitude":134},"frequency":18800000.0},{"impedance":{"magnitude":137},"frequency":19100000.0},{"impedance":{"magnitude":140},"frequency":19400000.0},{"impedance":{"magnitude":143},"frequency":19800000.0},{"impedance":{"magnitude":147},"frequency":20100000.0},{"impedance":{"magnitude":150},"frequency":20500000.0},{"impedance":{"magnitude":153},"frequency":20800000.0},{"impedance":{"magnitude":157},"frequency":21200000.0},{"impedance":{"magnitude":161},"frequency":21600000.0},{"impedance":{"magnitude":164},"frequency":21900000.0},{"impedance":{"magnitude":168},"frequency":22300000.0},{"impedance":{"magnitude":172},"frequency":22700000.0},{"impedance":{"magnitude":177},"frequency":23100000.0},{"impedance":{"magnitude":181},"frequency":23500000.0},{"impedance":{"magnitude":185},"frequency":23900000.0},{"impedance":{"magnitude":190},"frequency":24300000.0},{"impedance":{"magnitude":195},"frequency":24700000.0},{"impedance":{"magnitude":200},"frequency":25200000.0},{"impedance":{"magnitude":205},"frequency":25600000.0},{"impedance":{"magnitude":211},"frequency":26000000.0},{"impedance":{"magnitude":217},"frequency":26500000.0},{"impedance":{"magnitude":223},"frequency":27000000.0},{"impedance":{"magnitude":229},"frequency":27400000.0},{"impedance":{"magnitude":235},"frequency":27900000.0},{"impedance":{"magnitude":242},"frequency":28400000.0},{"impedance":{"magnitude":249},"frequency":28900000.0},{"impedance":{"magnitude":257},"frequency":29400000.0},{"impedance":{"magnitude":265},"frequency":29900000.0},{"impedance":{"magnitude":273},"frequency":30400000.0},{"impedance":{"magnitude":282},"frequency":30900000.0},{"impedance":{"magnitude":291},"frequency":31500000.0},{"impedance":{"magnitude":301},"frequency":32000000.0},{"impedance":{"magnitude":312},"frequency":32600000.0},{"impedance":{"magnitude":323},"frequency":33100000.0},{"impedance":{"magnitude":335},"frequency":33700000.0},{"impedance":{"magnitude":347},"frequency":34300000.0},{"impedance":{"magnitude":361},"frequency":34900000.0},{"impedance":{"magnitude":375},"frequency":35500000.0},{"impedance":{"magnitude":391},"frequency":36100000.0},{"impedance":{"magnitude":407},"frequency":36700000.0},{"impedance":{"magnitude":425},"frequency":37400000.0},{"impedance":{"magnitude":445},"frequency":38000000.0},{"impedance":{"magnitude":466},"frequency":38700000.0},{"impedance":{"magnitude":489},"frequency":39400000.0},{"impedance":{"magnitude":514},"frequency":40100000.0},{"impedance":{"magnitude":542},"frequency":40700000.0},{"impedance":{"magnitude":573},"frequency":41500000.0},{"impedance":{"magnitude":607},"frequency":42200000.0},{"impedance":{"magnitude":645},"frequency":42900000.0},{"impedance":{"magnitude":687},"frequency":43700000.0},{"impedance":{"magnitude":735},"frequency":44400000.0},{"impedance":{"magnitude":789},"frequency":45200000.0},{"impedance":{"magnitude":852},"frequency":46000000.0},{"impedance":{"magnitude":923},"frequency":46800000.0},{"impedance":{"magnitude":1010.0},"frequency":47600000.0},{"impedance":{"magnitude":1100.0},"frequency":48400000.0},{"impedance":{"magnitude":1210.0},"frequency":49200000.0},{"impedance":{"magnitude":1350.0},"frequency":50100000.0},{"impedance":{"magnitude":1500.0},"frequency":51000000.0},{"impedance":{"magnitude":1670.0},"frequency":51800000.0},{"impedance":{"magnitude":1850.0},"frequency":52700000.0},{"impedance":{"magnitude":2030.0},"frequency":53700000.0},{"impedance":{"magnitude":2160.0},"frequency":54600000.0},{"impedance":{"magnitude":2220.0},"frequency":55500000.0},{"impedance":{"magnitude":2170.0},"frequency":56500000.0},{"impedance":{"magnitude":2040.0},"frequency":57500000.0},{"impedance":{"magnitude":1870.0},"frequency":58500000.0},{"impedance":{"magnitude":1680.0},"frequency":59500000.0},{"impedance":{"magnitude":1510.0},"frequency":60500000.0},{"impedance":{"magnitude":1360.0},"frequency":61600000.0},{"impedance":{"magnitude":1230.0},"frequency":62700000.0},{"impedance":{"magnitude":1110.0},"frequency":63700000.0},{"impedance":{"magnitude":1010.0},"frequency":64800000.0},{"impedance":{"magnitude":930},"frequency":66000000.0},{"impedance":{"magnitude":858},"frequency":67100000.0},{"impedance":{"magnitude":795},"frequency":68300000.0},{"impedance":{"magnitude":740},"frequency":69500000.0},{"impedance":{"magnitude":691},"frequency":70700000.0},{"impedance":{"magnitude":648},"frequency":71900000.0},{"impedance":{"magnitude":610},"frequency":73200000.0},{"impedance":{"magnitude":576},"frequency":74400000.0},{"impedance":{"magnitude":545},"frequency":75700000.0},{"impedance":{"magnitude":517},"frequency":77000000.0},{"impedance":{"magnitude":491},"frequency":78400000.0},{"impedance":{"magnitude":468},"frequency":79700000.0},{"impedance":{"magnitude":447},"frequency":81100000.0},{"impedance":{"magnitude":427},"frequency":82500000.0},{"impedance":{"magnitude":409},"frequency":84000000.0},{"impedance":{"magnitude":392},"frequency":85400000.0},{"impedance":{"magnitude":376},"frequency":86900000.0},{"impedance":{"magnitude":362},"frequency":88400000.0},{"impedance":{"magnitude":348},"frequency":89900000.0},{"impedance":{"magnitude":336},"frequency":91500000.0},{"impedance":{"magnitude":324},"frequency":93100000.0},{"impedance":{"magnitude":313},"frequency":94700000.0},{"impedance":{"magnitude":302},"frequency":96300000.0},{"impedance":{"magnitude":292},"frequency":98000000.0},{"impedance":{"magnitude":283},"frequency":99700000.0},{"impedance":{"magnitude":274},"frequency":101000000.0},{"impedance":{"magnitude":266},"frequency":103000000.0},{"impedance":{"magnitude":258},"frequency":105000000.0},{"impedance":{"magnitude":250},"frequency":107000000.0},{"impedance":{"magnitude":243},"frequency":109000000.0},{"impedance":{"magnitude":236},"frequency":111000000.0},{"impedance":{"magnitude":229},"frequency":112000000.0},{"impedance":{"magnitude":223},"frequency":114000000.0},{"impedance":{"magnitude":217},"frequency":116000000.0},{"impedance":{"magnitude":211},"frequency":118000000.0},{"impedance":{"magnitude":206},"frequency":120000000.0},{"impedance":{"magnitude":201},"frequency":123000000.0},{"impedance":{"magnitude":195},"frequency":125000000.0},{"impedance":{"magnitude":191},"frequency":127000000.0},{"impedance":{"magnitude":186},"frequency":129000000.0},{"impedance":{"magnitude":181},"frequency":131000000.0},{"impedance":{"magnitude":177},"frequency":134000000.0},{"impedance":{"magnitude":173},"frequency":136000000.0},{"impedance":{"magnitude":169},"frequency":138000000.0},{"impedance":{"magnitude":165},"frequency":141000000.0},{"impedance":{"magnitude":161},"frequency":143000000.0},{"impedance":{"magnitude":157},"frequency":146000000.0},{"impedance":{"magnitude":154},"frequency":148000000.0},{"impedance":{"magnitude":150},"frequency":151000000.0},{"impedance":{"magnitude":147},"frequency":153000000.0},{"impedance":{"magnitude":144},"frequency":156000000.0},{"impedance":{"magnitude":141},"frequency":159000000.0},{"impedance":{"magnitude":138},"frequency":161000000.0},{"impedance":{"magnitude":135},"frequency":164000000.0},{"impedance":{"magnitude":132},"frequency":167000000.0},{"impedance":{"magnitude":129},"frequency":170000000.0},{"impedance":{"magnitude":126},"frequency":173000000.0},{"impedance":{"magnitude":124},"frequency":176000000.0},{"impedance":{"magnitude":121},"frequency":179000000.0},{"impedance":{"magnitude":119},"frequency":182000000.0},{"impedance":{"magnitude":116},"frequency":185000000.0},{"impedance":{"magnitude":114},"frequency":189000000.0},{"impedance":{"magnitude":111},"frequency":192000000.0},{"impedance":{"magnitude":109},"frequency":195000000.0},{"impedance":{"magnitude":107},"frequency":198000000.0},{"impedance":{"magnitude":105},"frequency":202000000.0},{"impedance":{"magnitude":103},"frequency":205000000.0},{"impedance":{"magnitude":101},"frequency":209000000.0},{"impedance":{"magnitude":98.9},"frequency":213000000.0},{"impedance":{"magnitude":97},"frequency":216000000.0},{"impedance":{"magnitude":95.1},"frequency":220000000.0},{"impedance":{"magnitude":93.2},"frequency":224000000.0},{"impedance":{"magnitude":91.5},"frequency":228000000.0},{"impedance":{"magnitude":89.7},"frequency":232000000.0},{"impedance":{"magnitude":88},"frequency":236000000.0},{"impedance":{"magnitude":86.3},"frequency":240000000.0},{"impedance":{"magnitude":84.7},"frequency":244000000.0},{"impedance":{"magnitude":83.1},"frequency":248000000.0},{"impedance":{"magnitude":81.5},"frequency":253000000.0},{"impedance":{"magnitude":80},"frequency":257000000.0},{"impedance":{"magnitude":78.5},"frequency":261000000.0},{"impedance":{"magnitude":77.1},"frequency":266000000.0},{"impedance":{"magnitude":75.6},"frequency":271000000.0},{"impedance":{"magnitude":74.2},"frequency":275000000.0},{"impedance":{"magnitude":72.9},"frequency":280000000.0},{"impedance":{"magnitude":71.5},"frequency":285000000.0},{"impedance":{"magnitude":70.2},"frequency":290000000.0},{"impedance":{"magnitude":68.9},"frequency":295000000.0},{"impedance":{"magnitude":67.7},"frequency":300000000.0}]}],"mechanical":{"length":{"nominal":0.0041},"width":{"nominal":0.0041},"height":{"nominal":0.002}},"thermal":{"operatingTemperature":{"minimum":-40,"maximum":125}},"provenance":[{"source":"manufacturerDatabase","sourceName":"Würth Elektronik database","sourceUrl":"https://www.we-online.com/components/products/datasheet/74438356010.pdf","retrievedDate":"2026-08-01"},{"source":"manufacturerDatabase","sourceName":"Würth Elektronik REDEXPERT","sourceUrl":"https://redexpert.we-online.com/redexpert/tc/valuesxms/48/4/149704","retrievedDate":"2026-09-04","fields":["manufacturerInfo.datasheetInfo.electrical.inductancePoints"]},{"source":"manufacturerDatabase","sourceName":"Würth Elektronik REDEXPERT","sourceUrl":"https://redexpert.we-online.com/redexpert/product/list/4","retrievedDate":"2026-09-04","fields":["core.functionalDescription.material","core.functionalDescription.type","core.functionalDescription.shape","core.functionalDescription.gapping"]},{"source":"manufacturerDatabase","sourceName":"Würth Elektronik REDEXPERT","sourceUrl":"https://redexpert.we-online.com/api/v2/simulations/chart/fzpi/articles/74438356010","retrievedDate":"2026-09-20","verification":"valuesReadFromSource","verificationDate":"2026-09-20","verificationMethod":"measured |Z|(f), 0 A DC bias","fields":["manufacturerInfo.datasheetInfo.electrical.impedancePoints"]},{"source":"manufacturerDatabase","sourceName":"Würth Elektronik REDEXPERT","sourceUrl":"https://redexpert.we-online.com/redexpert/product/list/4","retrievedDate":"2026-09-24","fields":["electrical.saturationCurrents","electrical.selfResonantFrequency"]},{"source":"manufacturerDatabase","sourceName":"Würth Elektronik REDEXPERT","sourceUrl":"https://redexpert.we-online.com/redexpert/product/list/4","retrievedDate":"2026-10-17","fields":["mechanical.height","thermal.operatingTemperature","electrical.inductance","electrical.dcResistance","electrical.ratedCurrents","electrical.selfResonantFrequency"],"verification":"valuesReadFromSource","verificationDate":"2026-10-17"},{"source":"manufacturerDat)JSON"
    R"JSON(asheet","sourceName":"Würth Elektronik datasheet","sourceUrl":"https://www.we-online.com/components/products/datasheet/74438356010.pdf","verificationMethod":"values read from the order-code datasheet PDF","retrievedDate":"2026-10-17","fields":["mechanical.length","mechanical.width"],"verification":"valuesReadFromSource","verificationDate":"2026-10-17"},{"source":"manufacturerDatabase","sourceName":"Würth Elektronik REDEXPERT product list","sourceUrl":"https://www.we-online.com/redexpert/spec/74438356010?ad","retrievedDate":"2026-10-18","fields":["electrical.saturationCurrentPeak"],"verification":"partNamed","verificationDate":"2026-10-18"}]}}}})JSON";

TEST_CASE("MAS DATASHEET WE 74438356010 inductor -> L + one series R from dcResistance", "[mas][wp0a2]") {
    const Fidelity real(Fidelity::Origin::DATASHEET);
    const json rec = json::parse(k74438356010);
    json leaf = MAS::mas_to_cias(rec, real, "L1", 0);
    CHECK(leaf.at("ports").size() == 2);
    REQUIRE(leaf.at("components").size() == 2);   // L + Rpri
    CHECK(atom_lp(leaf) == 1e-06);                  // inductance nominal
    const json& r = leaf.at("components").at(1);
    CHECK(r.at("name") == "Rpri");
    // dcResistance {nominal 0.012, maximum 0.015}: the PEAS resolver (preferred NOMINAL) gives 12 mOhm.
    CHECK(r.at("data").at("inputs").at("designRequirements").at("resistance").at("nominal") == 0.012);
}

TEST_CASE("MAS DATASHEET inductor without dcResistance -> DcResistanceMissing", "[mas][wp0a2][typed]") {
    // TEST INPUT: the 74438356010 record with its dcResistance removed (a part stating neither dcResistance nor
    // dcResistances). An inductor's resistance is never read from dcResistances, which its schema entry lacks.
    const Fidelity real(Fidelity::Origin::DATASHEET);
    json d = json::parse(k74438356010);
    d["magnetic"]["manufacturerInfo"]["datasheetInfo"]["electrical"][0].erase("dcResistance");
    CHECK(refusal([&] { MAS::mas_to_cias(d, real, "L1", 0); }) == MAS::MasErrorReason::DcResistanceMissing);
    std::optional<std::vector<std::string>> f;
    try { MAS::mas_to_cias(d, real, "L1", 0); } catch (const MAS::MasConversionError& e) { f = e.fields(); }
    CHECK(f == std::vector<std::string>{"dcResistance"});
}
