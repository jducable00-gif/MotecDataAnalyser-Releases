//---------------------------------------------------------------------------
// MotecSettingsForm.cpp � Implementation of the settings dialog.
//---------------------------------------------------------------------------

#pragma hdrstop

// WinSock for the LAN-IP lookup below; needed even when the web server (which normally calls WSAStartup) is off.
#include <winsock2.h>

#include <vcl.h>
#include "MotecSettingsForm.h"
#include "MotecSetupAnalyzer.h"
#include "MotecSetupForm.h"
#include <IniFiles.hpp>

// PMR INI helpers (defined in MotecSetupForm.cpp)
extern String ReadPmrBindAddressSetting();
extern void   SavePmrBindAddressSetting(const String& addr);
extern int     ReadPmrPortSetting();

// Tablet Viewer web server INI helpers (defined in MotecSetupForm.cpp)
extern bool   ReadWebServerEnabled();
extern void   SaveWebServerEnabled(bool enabled);
extern int    ReadWebServerPort();
extern void   SaveWebServerPort(int port);
extern String ReadWebServerBindAddress();
extern void   SaveWebServerBindAddress(const String& address);
extern bool   ReadWebServerAllowRemote();
extern void   SaveWebServerAllowRemote(bool allow);
extern int    ReadPreReleaseUpdatesSetting();
extern void   SavePreReleaseUpdatesSetting(bool pre);
extern bool ReadGenerateMoTecFileSetting();
extern void SaveGenerateMoTecFileSetting(bool on);


// Access to global thresholds and helper functions from other units
extern Thresholds g_thresholds;
extern String ThresholdsFilePath();

// Best-effort primary LAN IPv4 for the settings label. Self-contained WSA pair: Windows refcounts
// WSAStartup/WSACleanup per process, so this is independent of the TabletReportServer reference.
// Iterates ALL local addresses (gethostbyname returns them in adapter order) and picks the first
// that looks like a real private-LAN address — skipping loopback (127.x), APIPA/link-local
// (169.254.x, assigned to disconnected Ethernet ports), and other non-routable ranges.
static String getLocalLanIpForLabel()
{
    WSADATA wsa; bool started = (::WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    if (!started) return L"localhost";

    char namebuf[256];
    struct hostent* he = NULL;
    String result = L"";   // empty until we find a good candidate

    if (::gethostname(namebuf, sizeof(namebuf)) == 0)
        he = ::gethostbyname(namebuf);

    for (int i = 0; he != NULL && he->h_addr_list[i] != NULL; ++i) {
        const struct in_addr& addr = *reinterpret_cast<const struct in_addr*>(he->h_addr_list[i]);
        const unsigned char* b = reinterpret_cast<const unsigned char*>(&addr);

        // Skip loopback (127.x), APIPA/link-local (169.254.x — disconnected adapters)
        if (b[0] == 127 || b[0] == 169) continue;

        // Prefer private LAN ranges: 10.x, 172.16-31.x, 192.168.x
        bool isPrivate = false;
        if (b[0] == 10)                                        isPrivate = true;
        else if (b[0] == 172 && b[1] >= 16 && b[1] <= 31)      isPrivate = true;
        else if (b[0] == 192 && b[1] == 168)                   isPrivate = true;

        char buf[INET_ADDRSTRLEN];
        if (::inet_ntop(AF_INET, &addr, buf, sizeof(buf)) != NULL) {
            result = String(buf);
            if (isPrivate) break;   // best candidate found — stop scanning
        }
    }

    ::WSACleanup();
    if (result.Length() == 0) return L"localhost";
    return result;
} 

__fastcall TFormMotecSettings::TFormMotecSettings(TComponent* Owner)
    : TForm(Owner)
{
}

void __fastcall TFormMotecSettings::FormShow(TObject *Sender)
{
    TranslateUI();
    LoadFromThresholds();
    UpdateWebUrlLabel();   // show the tablet URL (IP+port) as soon as the dialog opens
}

void TFormMotecSettings::LoadFromThresholds()
{
    // General
    EditMinDamperSamples->Text = IntToStr((int)g_thresholds.minDamperSamples);
    EditMinValidLapTime->Text = FloatToStr(g_thresholds.minValidLapTimeMultiplier);
    EditMaxValidLapTime->Text = FloatToStr(g_thresholds.maxValidLapTimeMultiplier);

    ChkPreReleaseUpdates->Checked = (ReadPreReleaseUpdatesSetting() != 0);
    ChkGenerateMoTeCFile->Checked = ReadGenerateMoTecFileSetting();   // [General] live MoTeC-file export

    // Pressure (psi)
    EditPressLow->Text = FloatToStr(g_thresholds.pressureLowPsi);
    EditPressHigh->Text = FloatToStr(g_thresholds.pressureHighPsi);

    // Tyre temp spread (C) - per axle
    EditFrontMinSpread->Text  = FloatToStr(g_thresholds.camberMinSpreadFront);
    EditFrontMaxSpread->Text  = FloatToStr(g_thresholds.camberMaxSpreadFront);
    EditRearMinSpread->Text   = FloatToStr(g_thresholds.camberMinSpreadRear);
    EditRearMaxSpread->Text   = FloatToStr(g_thresholds.camberMaxSpreadRear);
    EditRearOuterVsFrontStiffC->Text = FloatToStr(g_thresholds.rearOuterVsFrontStiffC);

    // Damper 4-zone targets (%)
    // Damper 4-zone targets (%)
    EditHscTarget->Text = FloatToStr(g_thresholds.damperHscTarget);
    EditLscTarget->Text = FloatToStr(g_thresholds.damperLscTarget);
    EditLsrTarget->Text = FloatToStr(g_thresholds.damperLsrTarget);
    EditHsrTarget->Text = FloatToStr(g_thresholds.damperHsrTarget);
    EditZoneToleranceHsc->Text = FloatToStr(g_thresholds.damperZoneToleranceHsc);
    EditZoneToleranceLsc->Text = FloatToStr(g_thresholds.damperZoneToleranceLsc);
    EditZoneToleranceLsr->Text = FloatToStr(g_thresholds.damperZoneToleranceLsr);
    EditZoneToleranceHsr->Text = FloatToStr(g_thresholds.damperZoneToleranceHsr);
    EditDamperSlowSpeedRange->Text = FloatToStr(g_thresholds.damperSlowSpeedRange);
    EditHistogramYOffset->Text = FloatToStr(g_thresholds.histogramYOffset);
    EditHistogramMinYPct->Text = FloatToStr(g_thresholds.histogramMinYPct);

    // Handling detection
    EditBrakePedalMin->Text = FloatToStr(g_thresholds.brakePedalMin);
    EditThrottleMaxBraking->Text = FloatToStr(g_thresholds.throttleMaxBraking);
    EditSteerMinCornering->Text = FloatToStr(g_thresholds.steerMinCornering);

    // Thermal
    EditWaterTempMax->Text = FloatToStr(g_thresholds.waterTempMax);
    EditOilTempMax->Text = FloatToStr(g_thresholds.oilTempMax);

    // Diagnostic engine
    EditUsDetectMin->Text = FloatToStr(g_thresholds.understeerDetectMinPct);
    EditUsCritical->Text = FloatToStr(g_thresholds.understeerCriticalPct);
    EditUsProximitySpan->Text = FloatToStr(g_thresholds.understeerProximitySpanPct);
    EditOsDetectMin->Text = FloatToStr(g_thresholds.oversteerDetectMinPct);
    EditOsCritical->Text = FloatToStr(g_thresholds.oversteerCriticalPct);
    EditOsProximitySpan->Text = FloatToStr(g_thresholds.oversteerProximitySpanPct);
    EditBrakeTorqueMinInstab->Text = FloatToStr(g_thresholds.brakeTorqueMinForInstability);
    EditBrakeLockupMin->Text = FloatToStr(g_thresholds.brakeLockupMinPct);
    EditBumpstopEngageMin->Text = FloatToStr(g_thresholds.bumpstopEngagementMinPct);
    EditTcsConfounderMin->Text = FloatToStr(g_thresholds.tcsConfounderMinPct);
    EditAbsConfounderMin->Text = FloatToStr(g_thresholds.absConfounderMinPct);
    EditAbsConfounderBrakeMin->Text = FloatToStr(g_thresholds.absConfounderBrakeMinPct);

    // Corner segmentation (Stage 2a)
    ChkCornerEnabled->Checked = g_thresholds.cornerEnabled;
    EditCornerLatGMin->Text           = FloatToStr(g_thresholds.cornerLatGMin);
    EditCornerLatGReleaseMin->Text    = FloatToStr(g_thresholds.cornerLatGReleaseMin);
    EditCornerMinDuration->Text       = FloatToStr(g_thresholds.cornerMinDurationSec);
    EditCornerMergeGap->Text          = FloatToStr(g_thresholds.cornerMergeGapSec);
    EditCornerSmoothSec->Text         = FloatToStr(g_thresholds.cornerSmoothSec);
    EditCornerPeakProminence->Text    = FloatToStr(g_thresholds.cornerPeakProminenceMin);
    EditCornerMatchTolerance->Text    = FloatToStr(g_thresholds.cornerMatchToleranceM);
    EditCornerTier2Cap->Text          = FloatToStr(g_thresholds.cornerTier2ConfidenceCap);
    EditCornerMinSamples->Text        = IntToStr(g_thresholds.cornerMinSamples);
    EditCornerMinLapsReproduced->Text = IntToStr(g_thresholds.cornerMinLapsReproduced);
    EditCornerMinLapsTable->Text      = IntToStr(g_thresholds.cornerMinLapsForTable);
    EditBaselineMinCorners->Text      = IntToStr(g_thresholds.baselineMinCorners);
    EditBaselineMinLaps->Text         = IntToStr(g_thresholds.baselineMinLaps);
    EditCornerFlagSigma->Text         = FloatToStr(g_thresholds.flagSigma);
    EditCornerSteerUnstableMax->Text  = FloatToStr(g_thresholds.steerUnstableMax);
    EditCornerHighLatGClass->Text     = FloatToStr(g_thresholds.cornerHighLatGClassMin);
    EditCornerLowLatGClass->Text      = FloatToStr(g_thresholds.cornerLowLatGClassMax);
    EditCornerBenefitCostRatio->Text  = FloatToStr(g_thresholds.benefitCostRatioMin);
    EditCornerMaxRecsPerParam->Text   = IntToStr(g_thresholds.maxRecommendationsPerParam);
    // An unset net-recommendation threshold must show as empty, never as "0":
    // 0.0 is a real value that switches recommendations on (spec 11).
    EditCornerNetRecMin->Text = g_thresholds.netRecommendationMinPresent
        ? FloatToStr(g_thresholds.netRecommendationMin) : "";

    // PMR UDP network settings (from INI, not g_thresholds).
    // Empty stored value → show a grayed-out hint; empty still means "all interfaces".
    String pmrAddrStored = ReadPmrBindAddressSetting().Trim();
    if (pmrAddrStored.IsEmpty()) {
        EditPmrBindAddress->Text = "127.0.0.1";
        EditPmrBindAddress->Font->Color = clGray;
        pmrAddrShowingPlaceholder = true;
    } else {
        EditPmrBindAddress->Text = pmrAddrStored;
        EditPmrBindAddress->Font->Color = clWindowText;
        pmrAddrShowingPlaceholder = false;
    }
    EditPmrPort->Text = IntToStr(ReadPmrPortSetting());

    // Tablet Viewer web server settings (from INI, not g_thresholds)
    ChkWebServerEnabled->Checked = ReadWebServerEnabled();
    EditWebPort->Text = IntToStr(ReadWebServerPort());
    ChkWebServerLan->Checked = ReadWebServerAllowRemote();
    UpdateWebUrlLabel();
}

// Grayed-out "127.0.0.1" hint for the Bind Address field (this VCL has no PlaceholderText).
// Focus does NOT erase anything: it just selects all text in black so typing replaces it,
// exactly like editing a normal pre-filled value.
void __fastcall TFormMotecSettings::EditPmrBindAddressEnter(TObject *Sender)
{
    pmrAddrEditedOnFocus = false;
    if (pmrAddrShowingPlaceholder) {
        EditPmrBindAddress->Font->Color = clWindowText;  // hint becomes editable black text
        EditPmrBindAddress->SelectAll();
    }
}

void __fastcall TFormMotecSettings::EditPmrBindAddressChange(TObject *Sender)
{
    pmrAddrEditedOnFocus = true;
}

void __fastcall TFormMotecSettings::EditPmrBindAddressLeave(TObject *Sender)
{
    if (pmrAddrShowingPlaceholder && !pmrAddrEditedOnFocus) {
        // Focused but never typed → back to the gray hint (= empty value).
        EditPmrBindAddress->Font->Color = clGray;
    } else {
        pmrAddrShowingPlaceholder = false;  // real content, even if it was cleared on purpose
        EditPmrBindAddress->Font->Color = clWindowText;
    }
}

void TFormMotecSettings::SaveToThresholds()
{
    try {
        // Update global g_thresholds from UI
        g_thresholds.minDamperSamples = StrToIntDef(EditMinDamperSamples->Text, g_thresholds.minDamperSamples);
        g_thresholds.minValidLapTimeMultiplier = StrToFloatDef(EditMinValidLapTime->Text, g_thresholds.minValidLapTimeMultiplier);
        g_thresholds.maxValidLapTimeMultiplier = StrToFloatDef(EditMaxValidLapTime->Text, g_thresholds.maxValidLapTimeMultiplier);

        g_thresholds.pressureLowPsi = StrToFloatDef(EditPressLow->Text, g_thresholds.pressureLowPsi);
        g_thresholds.pressureHighPsi = StrToFloatDef(EditPressHigh->Text, g_thresholds.pressureHighPsi);

        g_thresholds.camberMinSpreadFront  = StrToFloatDef(EditFrontMinSpread->Text,  g_thresholds.camberMinSpreadFront);
        g_thresholds.camberMaxSpreadFront  = StrToFloatDef(EditFrontMaxSpread->Text,  g_thresholds.camberMaxSpreadFront);
        g_thresholds.camberMinSpreadRear   = StrToFloatDef(EditRearMinSpread->Text,   g_thresholds.camberMinSpreadRear);
        g_thresholds.camberMaxSpreadRear   = StrToFloatDef(EditRearMaxSpread->Text,   g_thresholds.camberMaxSpreadRear);
        g_thresholds.rearOuterVsFrontStiffC = StrToFloatDef(EditRearOuterVsFrontStiffC->Text, g_thresholds.rearOuterVsFrontStiffC);

        // Damper 4-zone targets (%)
        // Damper 4-zone targets (%)
        g_thresholds.damperHscTarget = StrToFloatDef(EditHscTarget->Text, g_thresholds.damperHscTarget);
        g_thresholds.damperLscTarget = StrToFloatDef(EditLscTarget->Text, g_thresholds.damperLscTarget);
        g_thresholds.damperLsrTarget = StrToFloatDef(EditLsrTarget->Text, g_thresholds.damperLsrTarget);
        g_thresholds.damperHsrTarget = StrToFloatDef(EditHsrTarget->Text, g_thresholds.damperHsrTarget);
        g_thresholds.damperZoneToleranceHsc = StrToFloatDef(EditZoneToleranceHsc->Text, g_thresholds.damperZoneToleranceHsc);
        g_thresholds.damperZoneToleranceLsc = StrToFloatDef(EditZoneToleranceLsc->Text, g_thresholds.damperZoneToleranceLsc);
        g_thresholds.damperZoneToleranceLsr = StrToFloatDef(EditZoneToleranceLsr->Text, g_thresholds.damperZoneToleranceLsr);
        g_thresholds.damperZoneToleranceHsr = StrToFloatDef(EditZoneToleranceHsr->Text, g_thresholds.damperZoneToleranceHsr);
        g_thresholds.damperSlowSpeedRange = StrToFloatDef(EditDamperSlowSpeedRange->Text, g_thresholds.damperSlowSpeedRange);
        g_thresholds.histogramYOffset = StrToFloatDef(EditHistogramYOffset->Text, g_thresholds.histogramYOffset);
        g_thresholds.histogramMinYPct = StrToFloatDef(EditHistogramMinYPct->Text, g_thresholds.histogramMinYPct);

        g_thresholds.brakePedalMin = StrToFloatDef(EditBrakePedalMin->Text, g_thresholds.brakePedalMin);
        g_thresholds.throttleMaxBraking = StrToFloatDef(EditThrottleMaxBraking->Text, g_thresholds.throttleMaxBraking);
        g_thresholds.steerMinCornering = StrToFloatDef(EditSteerMinCornering->Text, g_thresholds.steerMinCornering);

        g_thresholds.waterTempMax = StrToFloatDef(EditWaterTempMax->Text, g_thresholds.waterTempMax);
        g_thresholds.oilTempMax = StrToFloatDef(EditOilTempMax->Text, g_thresholds.oilTempMax);

        // Diagnostic engine
        g_thresholds.understeerDetectMinPct      = StrToFloatDef(EditUsDetectMin->Text, g_thresholds.understeerDetectMinPct);
        g_thresholds.understeerCriticalPct       = StrToFloatDef(EditUsCritical->Text, g_thresholds.understeerCriticalPct);
        g_thresholds.understeerProximitySpanPct  = StrToFloatDef(EditUsProximitySpan->Text, g_thresholds.understeerProximitySpanPct);
        g_thresholds.oversteerDetectMinPct       = StrToFloatDef(EditOsDetectMin->Text, g_thresholds.oversteerDetectMinPct);
        g_thresholds.oversteerCriticalPct        = StrToFloatDef(EditOsCritical->Text, g_thresholds.oversteerCriticalPct);
        g_thresholds.oversteerProximitySpanPct   = StrToFloatDef(EditOsProximitySpan->Text, g_thresholds.oversteerProximitySpanPct);
        g_thresholds.brakeTorqueMinForInstability = StrToFloatDef(EditBrakeTorqueMinInstab->Text, g_thresholds.brakeTorqueMinForInstability);
        g_thresholds.brakeLockupMinPct           = StrToFloatDef(EditBrakeLockupMin->Text, g_thresholds.brakeLockupMinPct);
        g_thresholds.bumpstopEngagementMinPct    = StrToFloatDef(EditBumpstopEngageMin->Text, g_thresholds.bumpstopEngagementMinPct);
        g_thresholds.tcsConfounderMinPct         = StrToFloatDef(EditTcsConfounderMin->Text, g_thresholds.tcsConfounderMinPct);
        g_thresholds.absConfounderMinPct         = StrToFloatDef(EditAbsConfounderMin->Text, g_thresholds.absConfounderMinPct);
        g_thresholds.absConfounderBrakeMinPct    = StrToFloatDef(EditAbsConfounderBrakeMin->Text, g_thresholds.absConfounderBrakeMinPct);

        // Corner segmentation (Stage 2a)
        g_thresholds.cornerEnabled            = ChkCornerEnabled->Checked;
        g_thresholds.cornerLatGMin            = StrToFloatDef(EditCornerLatGMin->Text,            g_thresholds.cornerLatGMin);
        g_thresholds.cornerLatGReleaseMin     = StrToFloatDef(EditCornerLatGReleaseMin->Text,     g_thresholds.cornerLatGReleaseMin);
        g_thresholds.cornerMinDurationSec     = StrToFloatDef(EditCornerMinDuration->Text,        g_thresholds.cornerMinDurationSec);
        g_thresholds.cornerMergeGapSec        = StrToFloatDef(EditCornerMergeGap->Text,           g_thresholds.cornerMergeGapSec);
        g_thresholds.cornerSmoothSec          = StrToFloatDef(EditCornerSmoothSec->Text,          g_thresholds.cornerSmoothSec);
        g_thresholds.cornerPeakProminenceMin  = StrToFloatDef(EditCornerPeakProminence->Text,     g_thresholds.cornerPeakProminenceMin);
        g_thresholds.cornerMatchToleranceM    = StrToFloatDef(EditCornerMatchTolerance->Text,     g_thresholds.cornerMatchToleranceM);
        g_thresholds.cornerTier2ConfidenceCap = StrToFloatDef(EditCornerTier2Cap->Text,           g_thresholds.cornerTier2ConfidenceCap);
        g_thresholds.cornerMinSamples         = StrToIntDef(EditCornerMinSamples->Text,           g_thresholds.cornerMinSamples);
        g_thresholds.cornerMinLapsReproduced  = StrToIntDef(EditCornerMinLapsReproduced->Text,    g_thresholds.cornerMinLapsReproduced);
        g_thresholds.cornerMinLapsForTable    = StrToIntDef(EditCornerMinLapsTable->Text,         g_thresholds.cornerMinLapsForTable);
        g_thresholds.baselineMinCorners       = StrToIntDef(EditBaselineMinCorners->Text,         g_thresholds.baselineMinCorners);
        g_thresholds.baselineMinLaps          = StrToIntDef(EditBaselineMinLaps->Text,            g_thresholds.baselineMinLaps);
        g_thresholds.flagSigma                = StrToFloatDef(EditCornerFlagSigma->Text,          g_thresholds.flagSigma);
        g_thresholds.steerUnstableMax         = StrToFloatDef(EditCornerSteerUnstableMax->Text,   g_thresholds.steerUnstableMax);
        g_thresholds.cornerHighLatGClassMin   = StrToFloatDef(EditCornerHighLatGClass->Text,      g_thresholds.cornerHighLatGClassMin);
        g_thresholds.cornerLowLatGClassMax    = StrToFloatDef(EditCornerLowLatGClass->Text,       g_thresholds.cornerLowLatGClassMax);
        g_thresholds.benefitCostRatioMin      = StrToFloatDef(EditCornerBenefitCostRatio->Text,   g_thresholds.benefitCostRatioMin);
        g_thresholds.maxRecommendationsPerParam = StrToIntDef(EditCornerMaxRecsPerParam->Text,    g_thresholds.maxRecommendationsPerParam);
        // Blank clears the key so the resolver emits nothing; a typed value (even 0) turns it on.
        if (EditCornerNetRecMin->Text.Trim().IsEmpty()) {
            g_thresholds.netRecommendationMinPresent = false;
        } else {
            g_thresholds.netRecommendationMin = StrToFloatDef(EditCornerNetRecMin->Text, g_thresholds.netRecommendationMin);
            g_thresholds.netRecommendationMinPresent = true;
        }

    } catch (...) {
        ShowMessage("Error: Invalid input values.");
        throw; 
    }
}

void __fastcall TFormMotecSettings::ButtonSaveClick(TObject *Sender)
{
    try {
        SaveToThresholds();
        
        // Write the updated g_thresholds to the INI file.
        TIniFile* ini = new TIniFile(ThresholdsFilePath());
        try {
            ini->WriteInteger("General", "MinDamperSamples", (int)g_thresholds.minDamperSamples);

            ini->WriteFloat("Pressure", "Low", g_thresholds.pressureLowPsi);
            ini->WriteFloat("Pressure", "High", g_thresholds.pressureHighPsi);

            ini->WriteFloat("TyreTemp", "CamberMinSpreadFront",  g_thresholds.camberMinSpreadFront);
            ini->WriteFloat("TyreTemp", "CamberMaxSpreadFront",  g_thresholds.camberMaxSpreadFront);
            ini->WriteFloat("TyreTemp", "CamberMinSpreadRear",   g_thresholds.camberMinSpreadRear);
            ini->WriteFloat("TyreTemp", "CamberMaxSpreadRear",   g_thresholds.camberMaxSpreadRear);
            ini->WriteFloat("TyreTemp", "RearOuterVsFrontStiffC", g_thresholds.rearOuterVsFrontStiffC);



            ini->WriteFloat("DamperZones", "HscTarget", g_thresholds.damperHscTarget);
            ini->WriteFloat("DamperZones", "LscTarget", g_thresholds.damperLscTarget);
            ini->WriteFloat("DamperZones", "LsrTarget", g_thresholds.damperLsrTarget);
            ini->WriteFloat("DamperZones", "HsrTarget", g_thresholds.damperHsrTarget);
            ini->WriteFloat("DamperZones", "ToleranceHsc", g_thresholds.damperZoneToleranceHsc);
            ini->WriteFloat("DamperZones", "ToleranceLsc", g_thresholds.damperZoneToleranceLsc);
            ini->WriteFloat("DamperZones", "ToleranceLsr", g_thresholds.damperZoneToleranceLsr);
            ini->WriteFloat("DamperZones", "ToleranceHsr", g_thresholds.damperZoneToleranceHsr);
            ini->WriteFloat("Damper", "SlowSpeedRange", g_thresholds.damperSlowSpeedRange);
            ini->WriteFloat("Damper", "HistogramYOffset", g_thresholds.histogramYOffset);
            ini->WriteFloat("Damper", "HistogramMinYPct", g_thresholds.histogramMinYPct);

            ini->WriteFloat("Handling", "BrakePedalMin", g_thresholds.brakePedalMin);
            ini->WriteFloat("Handling", "ThrottleMaxBraking", g_thresholds.throttleMaxBraking);
            ini->WriteFloat("Handling", "SteerMinCornering", g_thresholds.steerMinCornering);
            ini->WriteFloat("Lap", "MinValidTimeMult", g_thresholds.minValidLapTimeMultiplier);
            ini->WriteFloat("Lap", "MaxValidTimeMult", g_thresholds.maxValidLapTimeMultiplier);

            ini->WriteFloat("Diagnostic", "UndersteerDetectMinPct", g_thresholds.understeerDetectMinPct);
            ini->WriteFloat("Diagnostic", "UndersteerCriticalPct", g_thresholds.understeerCriticalPct);
            ini->WriteFloat("Diagnostic", "UndersteerProximitySpanPct", g_thresholds.understeerProximitySpanPct);
            ini->WriteFloat("Diagnostic", "OversteerDetectMinPct", g_thresholds.oversteerDetectMinPct);
            ini->WriteFloat("Diagnostic", "OversteerCriticalPct", g_thresholds.oversteerCriticalPct);
            ini->WriteFloat("Diagnostic", "OversteerProximitySpanPct", g_thresholds.oversteerProximitySpanPct);
            ini->WriteFloat("Diagnostic", "BrakeTorqueMinForInstability", g_thresholds.brakeTorqueMinForInstability);
            ini->WriteFloat("Diagnostic", "BrakeLockupMinPct", g_thresholds.brakeLockupMinPct);
            ini->WriteFloat("Diagnostic", "BumpstopEngagementMinPct", g_thresholds.bumpstopEngagementMinPct);
            ini->WriteFloat("Diagnostic", "TcsConfounderMinPct", g_thresholds.tcsConfounderMinPct);
            ini->WriteFloat("Diagnostic", "AbsConfounderMinPct", g_thresholds.absConfounderMinPct);
            ini->WriteFloat("Diagnostic", "AbsConfounderBrakeMinPct", g_thresholds.absConfounderBrakeMinPct);

            // Corner segmentation (Stage 2a). Key names must stay identical to
            // saveDefaultThresholds()/loadThresholdsPart1() in MotecSetupForm.cpp.
            ini->WriteInteger("CornerSegmentation", "Enabled", g_thresholds.cornerEnabled ? 1 : 0);
            ini->WriteFloat("CornerSegmentation", "LatGMin", g_thresholds.cornerLatGMin);
            ini->WriteFloat("CornerSegmentation", "LatGReleaseMin", g_thresholds.cornerLatGReleaseMin);
            ini->WriteFloat("CornerSegmentation", "MinDurationSec", g_thresholds.cornerMinDurationSec);
            ini->WriteFloat("CornerSegmentation", "MergeGapSec", g_thresholds.cornerMergeGapSec);
            ini->WriteFloat("CornerSegmentation", "SmoothSec", g_thresholds.cornerSmoothSec);
            ini->WriteFloat("CornerSegmentation", "PeakProminenceMin", g_thresholds.cornerPeakProminenceMin);
            ini->WriteInteger("CornerSegmentation", "MinSamples", g_thresholds.cornerMinSamples);
            ini->WriteInteger("CornerSegmentation", "MinLapsReproduced", g_thresholds.cornerMinLapsReproduced);
            ini->WriteFloat("CornerSegmentation", "HighLatGClassMin", g_thresholds.cornerHighLatGClassMin);
            ini->WriteFloat("CornerSegmentation", "LowLatGClassMax", g_thresholds.cornerLowLatGClassMax);
            ini->WriteFloat("CornerSegmentation", "MatchToleranceM", g_thresholds.cornerMatchToleranceM);
            ini->WriteFloat("CornerSegmentation", "Tier2ConfidenceCap", g_thresholds.cornerTier2ConfidenceCap);
            ini->WriteInteger("CornerSegmentation", "MinLapsForTable", g_thresholds.cornerMinLapsForTable);
            ini->WriteInteger("CornerSegmentation", "BaselineMinCorners", g_thresholds.baselineMinCorners);
            ini->WriteInteger("CornerSegmentation", "BaselineMinLaps", g_thresholds.baselineMinLaps);
            ini->WriteFloat("CornerSegmentation", "FlagSigma", g_thresholds.flagSigma);
            ini->WriteFloat("CornerSegmentation", "SteerUnstableMax", g_thresholds.steerUnstableMax);
            // A blank field means "unset": erase the key so the next load restores
            // the unset state instead of reading back a stale number (spec 11).
            if (g_thresholds.netRecommendationMinPresent)
                ini->WriteFloat("CornerSegmentation", "NetRecommendationMin", g_thresholds.netRecommendationMin);
            else
                ini->DeleteKey("CornerSegmentation", "NetRecommendationMin");
            ini->WriteFloat("CornerSegmentation", "BenefitCostRatioMin", g_thresholds.benefitCostRatioMin);
            ini->WriteInteger("CornerSegmentation", "MaxRecommendationsPerParam", g_thresholds.maxRecommendationsPerParam);

        } __finally {
            delete ini;
        }

        // PMR network settings → MotecDataAnalyser.ini [PMR] section (separate file).
        // If the gray hint is showing, treat it as empty (= all interfaces), never persist "127.0.0.1".
        String pmrAddrOut = pmrAddrShowingPlaceholder ? "" : EditPmrBindAddress->Text.Trim();
        SavePmrBindAddressSetting(pmrAddrOut);
        int pmrPort = StrToIntDef(EditPmrPort->Text, 7576);
        if (pmrPort < 1 || pmrPort > 65535) {
            ShowMessage("PMR port must be between 1 and 65535.");
            return;
        }

        TIniFile* iniMain = new TIniFile(ExtractFilePath(Application->ExeName) + "MotecDataAnalyser.ini");
        try {
            iniMain->WriteInteger("PMR", "Port", pmrPort);
        } __finally {
            delete iniMain;
        }

        // Tablet Viewer web server settings → [WebServer] section (same INI file).
        int webPort = StrToIntDef(EditWebPort->Text, 8765);
        if (webPort < 1024 || webPort > 65535) {
            ShowMessage("Tablet viewer port must be between 1024 and 65535.");
            return;
        }
        UpdateWebUrlLabel();   // refresh the tablet URL label on enable/disable toggle
    SaveWebServerEnabled(ChkWebServerEnabled->Checked);
        SaveWebServerPort(webPort);
        // P1-6: the LAN checkbox is the only knob the user gets; it drives both the
        // bind address and the opt-in flag the server insists on before binding.
        SaveWebServerBindAddress(ChkWebServerLan->Checked ? "0.0.0.0" : "127.0.0.1");
        SaveWebServerAllowRemote(ChkWebServerLan->Checked);

        // Live-apply: start/stop the server immediately without restarting.
        FormMotecSetup->ApplyWebServerSettings();

        SavePreReleaseUpdatesSetting(ChkPreReleaseUpdates->Checked);
        // Live MoTeC-file export (General tab): persist, then apply immediately on the main form.
        SaveGenerateMoTecFileSetting(ChkGenerateMoTeCFile->Checked);
        FormMotecSetup->ApplyGenerateMoTecFileSetting(ChkGenerateMoTeCFile->Checked);   // [General] persiste le choix de feed (re-fetch cote form principale)

        ModalResult = mrOk;
    } catch (...) {
        // Error message already shown in SaveToThresholds
    }
}

void __fastcall TFormMotecSettings::ButtonCancelClick(TObject *Sender)
{
    ModalResult = mrCancel;
}

// Phase D3: live start/stop on checkbox toggle — persist immediately so the running app reacts.
void __fastcall TFormMotecSettings::ChkWebServerEnabledClick(TObject *Sender)
{
    UpdateWebUrlLabel();   // refresh the tablet URL label on enable/disable toggle
    SaveWebServerEnabled(ChkWebServerEnabled->Checked);
    FormMotecSetup->ApplyWebServerSettings();
}

// P1-6: LAN exposure is opt-in and takes effect immediately, so the checkbox has to
// persist and restart the server just like the enable checkbox does.
void __fastcall TFormMotecSettings::ChkWebServerLanClick(TObject *Sender)
{
    SaveWebServerBindAddress(ChkWebServerLan->Checked ? "0.0.0.0" : "127.0.0.1");
    SaveWebServerAllowRemote(ChkWebServerLan->Checked);
    UpdateWebUrlLabel();
    FormMotecSetup->ApplyWebServerSettings();
}

// Phase D-style live toggle (no Save needed): persist the MoTeC-file export flag and apply it
// immediately on the main form, mirroring ChkWebServerEnabledClick.
void __fastcall TFormMotecSettings::ChkGenerateMoTeCFileClick(TObject *Sender)
{
    SaveGenerateMoTecFileSetting(ChkGenerateMoTeCFile->Checked);
    FormMotecSetup->ApplyGenerateMoTecFileSetting(ChkGenerateMoTeCFile->Checked);
}

void TFormMotecSettings::UpdateWebUrlLabel()
{
    const int port = StrToIntDef(EditWebPort->Text, 8765);
    const bool lan = ChkWebServerLan->Checked;
    const bool isFr = (TFormMotecSetup::ReadReportLanguageSetting() == ReportLanguage::French);

    // The host must be the one the server actually binds. Advertising the LAN IP
    // while listening on loopback reads as "reachable from the tablet" when it isn't.
    const String host = lan ? getLocalLanIpForLabel() : String("127.0.0.1");
    LblWebUrl->Caption = "http://" + host + ":" + IntToStr(port);
    // Dim the URL while disabled so it reads as informational, not active.
    if (ChkWebServerEnabled->Checked)
        LblWebUrl->Font->Color = clNavy;
    else
        LblWebUrl->Font->Color = clGray;

    // Say out loud who can reach the report. The token is the only thing standing
    // between the link and a stranger, so the exposure must never be implicit.
    if (lan) {
        LblWebScope->Caption = isFr
            ? "Accessible depuis : tout appareil de votre réseau — toute personne disposant du lien peut lire vos rapports"
            : "Reachable from: any device on your network — anyone with this link can read your reports";
        LblWebScope->Font->Color = clRed;
    } else {
        LblWebScope->Caption = isFr
            ? "Accessible depuis : ce PC uniquement (127.0.0.1)"
            : "Reachable from: this PC only (127.0.0.1)";
        LblWebScope->Font->Color = clGray;
    }

    // P1-6: the token is generated by the running server, so this is the only
    // place the user can copy the real link from.
    const String accessUrl = FormMotecSetup ? FormMotecSetup->TabletAccessUrl() : String();
    if (!accessUrl.IsEmpty()) {
        LblWebToken->Caption = "Access URL: " + accessUrl;
        LblWebToken->Font->Color = clWindowText;
    } else {
        LblWebToken->Caption = isFr
            ? "URL d'accès : (serveur arrêté — activez-le pour obtenir le lien)"
            : "Access URL: (server stopped — enable it to get the link)";
        LblWebToken->Font->Color = clGray;
    }
}

void __fastcall TFormMotecSettings::EditWebPortChange(TObject *Sender)
{
    UpdateWebUrlLabel();   // live-update the URL while the user types a new port
}

#pragma package(smart_init)

#pragma resource "*.dfm"

TFormMotecSettings *FormMotecSettings;

void TFormMotecSettings::TranslateUI()
{
    ReportLanguage lang = TFormMotecSetup::ReadReportLanguageSetting();
    bool isFr = (lang == ReportLanguage::French);

    Caption = isFr ? "Réglages des Seuils" : "Threshold Settings";

    TabGeneral->Caption = isFr ? "Général" : "General";
    TabTyre->Caption = isFr ? "Pneus" : "Tyre";
    TabHandling->Caption = isFr ? "Comportement" : "Handling";
    TabThermal->Caption = isFr ? "Thermique" : "Thermal";
    TabSuspension->Caption = isFr ? "Suspension" : "Suspension";
    TabPmr->Caption = isFr ? "PMR UDP" : "PMR UDP";

    GroupGeneral->Caption = isFr ? "Échantillonnage et Confiance" : "Sampling & Confidence";
    LblMinDamperSamples->Caption = isFr ? "Nb min échantillons amortisseurs :" : "Min Damper Samples:";
    GroupLapValidity->Caption = isFr ? "Temps de tour valide" : "Valid Lap Time";
    LblMinValidLapTime->Caption = isFr ? "Temps min. tour valide (x meilleur):" : "Min Valid Lap Time (x best):";
    LblMaxValidLapTime->Caption = isFr ? "Temps max. tour valide (x meilleur):" : "Max Valid Lap Time (x best):";
    ChkPreReleaseUpdates->Caption = isFr ? "Recevoir aussi les versions pré-release (testeurs)" : "Also receive pre-releases (testers)";
    LblPrereleaseHint->Caption   = isFr ? "Le self-update regarde aussi le dépôt Pre-Releases ; la version installable la plus récente gagne." : "The update check also looks at the Pre-Releases repository; the newest installable version wins.";
    GroupGenerateMoTeCFile->Caption = isFr ? "Export MoTeC en direct" : "Live MoTeC File Export";
    ChkGenerateMoTeCFile->Caption   = isFr ? "Générer un fichier .ldx pendant la capture live (session complète)" : "Record a .ldx file during live capture (full session)";

    GroupTyrePressure->Caption = isFr ? "Pression (psi)" : "Pressure (psi)";
    LblPressLow->Caption = isFr ? "Minimum :" : "Low:";
    LblPressHigh->Caption = isFr ? "Maximum :" : "High:";

    GroupTyreTemp->Caption = isFr ? "Température (C)" : "Temperature (C)";
    LblFrontMinSpread->Caption  = isFr ? "Écart Int/Ext Avant Min :" : "Front Inner/Outer Spread Min:";
    LblFrontMaxSpread->Caption  = isFr ? "Écart Int/Ext Avant Max :" : "Front Inner/Outer Spread Max:";
    LblRearMinSpread->Caption   = isFr ? "Écart Int/Ext Arrière Min :" : "Rear Inner/Outer Spread Min:";
    LblRearMaxSpread->Caption   = isFr ? "Écart Int/Ext Arrière Max :" : "Rear Inner/Outer Spread Max:";
    LblRearOuterVsFrontStiffC->Caption = isFr ? "Écart externe Arrière vs Avant (°C) :" : "Rear Outer vs Front Temp Diff:";

    GroupDamperZones->Caption = isFr ? "Cibles 4 Zones Amortisseur (%)" : "Damper 4-Zone Targets (%)";
	LblHscTarget->Caption = isFr ? "Comp. Rapide :" : "Hi Comp:";
	LblLscTarget->Caption = isFr ? "Comp. Lente :" : "Lo Comp:";
	LblLsrTarget->Caption = isFr ? "Détente Lente :" : "Lo Rebound:";
	LblHsrTarget->Caption = isFr ? "Détente Rapide :" : "Hi Rebound:";
    LblZoneToleranceHsc->Caption = isFr ? "Tol. HSC (%) :" : "HSC Tol. (%):";
    LblZoneToleranceLsr->Caption = isFr ? "Tol. LSR (%) :" : "LSR Tol. (%):";
    LblZoneToleranceLsc->Caption = isFr ? "Tol. LSC (%) :" : "LSC Tol. (%):";
    LblZoneToleranceHsr->Caption = isFr ? "Tol. HSR (%) :" : "HSR Tol. (%):";
	LblDamperSlowSpeedRange->Caption = isFr ? "Largeur Bande Vitesse Lente (mm/s) :" : "Slow Speed Range (mm/s):";
    LblHistogramYOffset->Caption = isFr ? "Marge axe Y histogramme (%) :" : "Histogram Y-axis headroom (%):";
	LblHistogramMinYPct->Caption = isFr ? "Échelle axe Y minimum (%) :" : "Minimum Y-axis range (%):";

    GroupHandling->Caption = isFr ? "Seuils de Détection" : "Detection Thresholds";
    LblBrakePedalMin->Caption = isFr ? "Pédale Frein Min :" : "Brake Pedal Min:";
    LblThrottleMaxBraking->Caption = isFr ? "Accélérateur Max au freinage :" : "Throttle Max Braking:";
    LblSteerMinCornering->Caption = isFr ? "Direction Min en virage :" : "Steer Min Cornering:";

    GroupThermal->Caption = isFr ? "Seuils Thermiques Moteur" : "Engine Thermal Thresholds";
    LblWaterTempMax->Caption = isFr ? "Temp Eau Max :" : "Max Water Temp:";
    LblOilTempMax->Caption = isFr ? "Temp Huile Max :" : "Max Oil Temp:";

    GroupPmrNetwork->Caption = isFr ? "Réglages Réseau UDP" : "UDP Network Settings";
    LblPmrBindAddress->Caption = isFr ? "Adresse de liaison (IP) :" : "Bind Address:";
    LblPmrPort->Caption = isFr ? "Port UDP :" : "UDP Port:";
    LblPmrHint->Caption = isFr ? "(Laisser vide pour écouter sur toutes les interfaces)" : "(Leave Bind Address empty to listen on all interfaces)";

    TabTablet->Caption = isFr ? "Visionneuse Tablette" : "Tablet Viewer";
    GroupWebServer->Caption = isFr ? "Serveur Web Local" : "Local Web Server";
    ChkWebServerEnabled->Caption = isFr ? "Activer le visionneur de rapport tablette (serveur web local)" : "Enable tablet report viewer (local web server)";
    LblWebPort->Caption = isFr ? "Port HTTP :" : "HTTP Port:";
    ChkWebServerLan->Caption = isFr
        ? "Autoriser les autres appareils de mon réseau à ouvrir le rapport (toutes les interfaces)"
        : "Allow other devices on my network to open the report (binds all interfaces)";
    LblWebHint->Caption = isFr
		? "(Quand activé, un serveur web local permet aux appareils Mobiles de voir les résultats d'analyse automatiquement.\r\nLe lien ci-dessous contient un jeton d'accès : toute personne qui le possède peut lire vos rapports. Le Pare-feu Windows demandera une autorisation à la première activation pour le port configuré.)"
        : "(When enabled, a local web server runs so mobil devices can view analysis results automatically.\r\nThe link below carries an access token: anyone who has it can read your reports. Windows Firewall will prompt once on first start to allow inbound connections on the configured port.)";

    TabDiagnostics->Caption = isFr ? "Diagnostic" : "Diagnostics";
    GroupDiagnostics->Caption = isFr ? "Moteur de diagnostic" : "Diagnostic Engine";
    LblUsDetectMin->Caption = isFr ? "Sous-virage : détection min (%) :" : "Understeer detect min (%):";
    LblUsCritical->Caption = isFr ? "Sous-virage : critique (%) :" : "Understeer critical (%):";
    LblUsProximitySpan->Caption = isFr ? "Sous-virage : plage de proximité (%) :" : "Understeer proximity span (%):";
    LblOsDetectMin->Caption = isFr ? "Sur-virage : détection min (%) :" : "Oversteer detect min (%):";
    LblOsCritical->Caption = isFr ? "Sur-virage : critique (%) :" : "Oversteer critical (%):";
    LblOsProximitySpan->Caption = isFr ? "Sur-virage : plage de proximité (%) :" : "Oversteer proximity span (%):";
    LblBrakeTorqueMinInstab->Caption = isFr ? "Couple de frein min pour instabilité :" : "Brake torque min for instability:";
    LblBrakeLockupMin->Caption = isFr ? "Blocage de frein min (%) :" : "Brake lockup min (%):";
    LblBumpstopEngageMin->Caption = isFr ? "Engagement butée de compression min (%) :" : "Bumpstop engagement min (%):";
    LblTcsConfounderMin->Caption = isFr ? "Confondeur TCS min (%) :" : "TCS confounder min (%):";
    LblAbsConfounderMin->Caption = isFr ? "Confondeur ABS min (%) :" : "ABS confounder min (%):";
    LblAbsConfounderBrakeMin->Caption = isFr ? "Confondeur ABS : frein min (%) :" : "ABS confounder brake min (%):";

    TabCorner->Caption = isFr ? "Virages" : "Corners";
    GroupCorner->Caption = isFr ? "Segmentation des virages" : "Corner Segmentation";
    ChkCornerEnabled->Caption = isFr ? "Activer la segmentation des virages" : "Enable corner segmentation";
    LblCornerLatGMin->Caption = isFr ? "Début de virage |acc. lat| (g) :" : "Corner start |latG| (g):";
    LblCornerLatGReleaseMin->Caption = isFr ? "Fin de virage |acc. lat| (g) :" : "Corner release |latG| (g):";
    LblCornerMinDuration->Caption = isFr ? "Durée min d'un virage (s) :" : "Min corner duration (s):";
    LblCornerMergeGap->Caption = isFr ? "Intervalle de fusion (s) :" : "Merge gap (s):";
    LblCornerSmoothSec->Caption = isFr ? "Lissage acc. lat (s) :" : "LatG smoothing (s):";
    LblCornerPeakProminence->Caption = isFr ? "Proéminence min du pic (g) :" : "Min peak prominence (g):";
    LblCornerMatchTolerance->Caption = isFr ? "Tolérance appex (m) :" : "Apex match tol. (m):";
    LblCornerTier2Cap->Caption = isFr ? "Plafond confiance niveau 2 :" : "Tier-2 confidence cap:";
    LblCornerMinSamples->Caption = isFr ? "Échantillons min / virage :" : "Min samples/corner:";
    LblCornerMinLapsReproduced->Caption = isFr ? "Tours min pour une tendance :" : "Min laps for a tendency:";
    LblCornerMinLapsTable->Caption = isFr ? "Tours min pour afficher le virage :" : "Min laps to list corner:";
    LblBaselineMinCorners->Caption = isFr ? "Virages min / référence :" : "Min corners/baseline:";
    LblBaselineMinLaps->Caption = isFr ? "Tours min / référence :" : "Min laps/baseline:";
    LblCornerFlagSigma->Caption = isFr ? "Sigma de détection (MAD) :" : "Flag sigma (MAD):";
    LblCornerSteerUnstableMax->Caption = isFr ? "Dispersion direction max (deg) :" : "Max steer spread (deg):";
    LblCornerHighLatGClass->Caption = isFr ? "Classe haute : acc. lat min (g) :" : "High class |latG| min (g):";
    LblCornerLowLatGClass->Caption = isFr ? "Classe basse : acc. lat max (g) :" : "Low class |latG| max (g):";
    LblCornerBenefitCostRatio->Caption = isFr ? "Rapport bénéfice/coût min :" : "Min benefit/cost ratio:";
    LblCornerMaxRecsPerParam->Caption = isFr ? "Recommandations max / paramètre :" : "Max recs per parameter:";
    LblCornerNetRecMin->Caption = isFr ? "Seuil recommandation nette :" : "Net recommendation min:";
    LblCornerHint->Caption = isFr
        ? "« Seuil recommandation nette » vide = aucune recommandation de réglage n'est émise. Un redémarrage est requis après l'enregistrement."
        : "Empty \"Net recommendation min\" = no setup recommendations are emitted. Restart is required after saving.";

    ButtonSave->Caption = isFr ? "Enregistrer" : "Save";
    ButtonCancel->Caption = isFr ? "Annuler" : "Cancel";
}

#pragma package(smart_init)


