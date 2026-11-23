#pragma once
#include <string>
#include <cstddef>

// Presentation labels for the diagnostic catalog ids.
//
// The rule catalog (RuleConfig::buildDefaults) stores machine-readable ids for
// symptoms, causes and adjustments. The report used to render them by humanising
// the snake_case id, which produced English-only pseudo-labels such as
// "Camber too negative" or "Ride Height Front" even in the French report.
//
// These tables give the French report real wording. The English report keeps the
// humanised id on purpose: the catalog is the source of truth for English, and a
// second English table would be a second thing to keep in sync for no gain to an
// English reader.
//
// An id that is not listed here (e.g. one contributed by rules.json) falls back
// to humanizeCauseId(), so a new catalog entry still renders — in English —
// instead of disappearing from the report.
//
// Encoding: this file must be saved as UTF-8 *with* BOM, like
// MotecSetupAnalyzer.h and LapReportGenerator.cpp. bcc32c then reads it as UTF-8
// and emits the narrow literals in the ANSI codepage (CP1252), which is what
// String() and reportjson::toUtf8() expect. Without the BOM the accented bytes
// are emitted raw and reach the UI double-encoded.
namespace reportlabels {

// Turn a snake_case catalog id into a Capitalised Two Word label.
// The underscores become spaces; without that the report shows run-together
// words such as "RearReboundTooHigh".
inline std::string humanizeCauseId(const std::string& id) {
    std::string out;
    out.reserve(id.size());
    bool capNext = true;
    for (char c : id) {
        if (c == '_') {
            if (!out.empty()) out += ' ';
            capNext = true;
            continue;
        }
        out += (capNext && c >= 'a' && c <= 'z') ? char(c - 32) : c;   // toupper via ASCII offset
        capNext = false;
    }
    return out;
}

// ---------------------------------------------------------------------------
// French tables. Keys must match the ids in RuleConfig::buildDefaults():
//   symptom    = RuleSymptom::id
//   cause      = 2nd argument of addCause()
//   adjustment = 3rd argument of addCause()
// ---------------------------------------------------------------------------

inline const char* frenchSymptomLabel(const std::string& id) {
    static const struct { const char* id; const char* fr; } kTable[] = {
        { "rear_traction_loss_on_exit",    "Perte de motricité arrière en sortie" },
        { "front_understeer_entry",        "Sous-virage à l'entrée en virage" },
        { "front_understeer_exit",         "Sous-virage en sortie de virage" },
        { "rear_oversteer_entry",          "Survirage à l'entrée en virage" },
        { "bumpstop_engagement",           "Contact en butée d'amortisseur" },
        { "brake_instability",             "Instabilité au freinage" },
        { "damper_high_speed_share",       "Part de mouvements à haute vitesse" },
        { "damper_low_speed_stiff",        "Amortissement basse vitesse trop raide" },
        { "damper_asymmetry_bump",         "Asymétrie compression/détente (compression)" },
        { "damper_asymmetry_rebound",      "Asymétrie compression/détente (détente)" },
    };
    for (std::size_t i = 0; i < sizeof(kTable) / sizeof(kTable[0]); ++i)
        if (id == kTable[i].id) return kTable[i].fr;
    return 0;
}

inline const char* frenchCauseLabel(const std::string& id) {
    static const struct { const char* id; const char* fr; } kTable[] = {
        { "rear_rebound_too_high",         "Détente arrière trop raide" },
        { "rear_spring_too_stiff",         "Ressort arrière trop raide" },
        { "rear_spring_too_soft",          "Ressort arrière trop souple" },
        { "rear_pressure_low",             "Pression arrière trop basse" },
        { "rear_pressure_high",            "Pression arrière trop élevée" },
        { "rear_roll_stiffness_high",      "Rigidité en roulis arrière trop élevée" },
        { "differential_too_locking",      "Différentiel trop verrouillé" },
        { "differential_too_open",         "Différentiel trop ouvert" },
        { "front_camber_insufficient",     "Carrossage avant insuffisant" },
        { "front_roll_stiffness_high",     "Rigidité en roulis avant trop élevée" },
        { "front_pressure_low",            "Pression avant trop basse" },
        { "front_rebound_too_soft",        "Détente avant trop souple" },
        { "front_damping_too_soft",        "Amortissement avant trop souple" },
        { "front_spring_too_soft",         "Ressort avant trop souple" },
        { "aero_balance_front_heavy",      "Équilibre aéro trop sur l'avant" },
        { "spring_too_soft",               "Ressort trop souple" },
        { "spring_rate_too_soft",          "Raideur de ressort trop faible" },
        { "spring_rate_too_stiff",         "Raideur de ressort trop élevée" },
        { "spring_preload_imbalanced",     "Précharge de ressort déséquilibrée" },
        { "ride_height_too_low",           "Hauteur de caisse trop basse" },
        { "ride_height_too_high",          "Hauteur de caisse trop haute" },
        { "low_speed_damping_too_soft",    "Amortissement basse vitesse trop souple" },
        { "low_speed_damping_too_high",    "Amortissement basse vitesse trop élevé" },
        { "high_speed_damping_too_low",    "Amortissement haute vitesse trop faible" },
        { "bump_too_soft",                 "Compression trop souple" },
        { "bump_too_stiff",                "Compression trop raide" },
        { "rebound_too_soft",              "Détente trop souple" },
        { "rebound_too_stiff",             "Détente trop raide" },
        { "bumpstop_too_hard",             "Butée d'amortisseur trop dure" },
        { "bumpstop_not_engaging",         "Butée d'amortisseur jamais atteinte" },
        { "brake_bias_too_rear",           "Répartition de freinage trop sur l'arrière" },
        { "other",                         "Autre" },
    };
    for (std::size_t i = 0; i < sizeof(kTable) / sizeof(kTable[0]); ++i)
        if (id == kTable[i].id) return kTable[i].fr;
    return 0;
}

inline const char* frenchAdjustmentLabel(const std::string& id) {
    static const struct { const char* id; const char* fr; } kTable[] = {
        { "reduce_rear_rebound",           "Réduire la détente arrière" },
        { "soften_rear_spring",            "Soupler le ressort arrière" },
        { "stiffen_rear_spring",           "Raidir le ressort arrière" },
        { "reduce_diff_lock",              "Réduire le verrouillage du différentiel" },
        { "increase_diff_lock",            "Augmenter le verrouillage du différentiel" },
        { "increase_rear_pressure",        "Augmenter la pression arrière" },
        { "reduce_rear_pressure",          "Réduire la pression arrière" },
        { "increase_front_camber",         "Augmenter le carrossage avant" },
        { "soften_front_anti_roll",        "Soupler la barre antiroulis avant" },
        { "soften_rear_anti_roll",         "Soupler la barre antiroulis arrière" },
        { "increase_front_pressure",       "Augmenter la pression avant" },
        { "increase_front_rebound",        "Augmenter la détente avant" },
        { "increase_front_damping",        "Augmenter l'amortissement avant" },
        { "stiffen_front_spring",          "Raidir le ressort avant" },
        { "reduce_front_downforce",        "Réduire l'appui avant" },
        { "stiffen_spring",                "Raidir les ressorts" },
        { "soften_spring",                 "Soupler les ressorts" },
        { "raise_ride_height",             "Relever la hauteur de caisse" },
        { "lower_ride_height",             "Abaisser la hauteur de caisse" },
        { "increase_low_speed_damping",    "Augmenter l'amortissement basse vitesse" },
        { "reduce_low_speed_damping",      "Réduire l'amortissement basse vitesse" },
        { "increase_high_speed_damping",   "Augmenter l'amortissement haute vitesse" },
        { "increase_bump_damping",         "Augmenter l'amortissement en compression" },
        { "reduce_bump_damping",           "Réduire l'amortissement en compression" },
        { "increase_rebound_damping",      "Augmenter l'amortissement en détente" },
        { "reduce_rebound_damping",        "Réduire l'amortissement en détente" },
        { "adjust_preload",                "Ajuster la précharge des ressorts" },
        { "softer_bumpstop",               "Butées d'amortisseur plus souples" },
        { "check_bumpstop",                "Vérifier les butées d'amortisseur" },
        { "shift_bias_forward",            "Décaler la répartition de freinage vers l'avant" },
        { "review_setup",                  "Revoir le réglage global" },
    };
    for (std::size_t i = 0; i < sizeof(kTable) / sizeof(kTable[0]); ++i)
        if (id == kTable[i].id) return kTable[i].fr;
    return 0;
}

// ---------------------------------------------------------------------------
// Public label helpers: French table first, humanised id as the fallback.
// ---------------------------------------------------------------------------

inline std::string symptomLabel(const std::string& id, bool fr) {
    if (fr) { if (const char* s = frenchSymptomLabel(id)) return s; }
    return humanizeCauseId(id);
}

inline std::string causeLabel(const std::string& id, bool fr) {
    if (fr) { if (const char* s = frenchCauseLabel(id)) return s; }
    return humanizeCauseId(id);
}

inline std::string adjustmentLabel(const std::string& id, bool fr) {
    if (fr) { if (const char* s = frenchAdjustmentLabel(id)) return s; }
    return humanizeCauseId(id);
}

} // namespace reportlabels
