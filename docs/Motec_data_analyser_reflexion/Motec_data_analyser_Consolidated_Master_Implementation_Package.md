# Consolidated Master Implementation Package

> **SUPERSEDED — do not implement.** Replaced by
> [`Motec_data_analyser_Stage2_Corner_Behaviour_Lap_Tendency.md`](./Motec_data_analyser_Stage2_Corner_Behaviour_Lap_Tendency.md).
> Retained for history only. The Qt6 stack migration, SQLite store, `.atnaspkg` sharing,
> in-app model training and the neural/XGBoost prediction layers described here are **not**
> requirements; see §2 and §9 of the Stage 2 document for why.
> Still valid and carried forward: the RaceEngineer output contract, the mandatory
> `{Confidence, SampleCount, LastUpdated}` metadata, and "observed" rather than "measured"
> naming for inferred physics.

## Status
Superseded. Historical architecture sketch for a different product (ATNAS).

---



1. Added DataQualityEngine.
2. Added Drivers entity.
3. Renamed inferred physics metrics to observed metrics.
4. Confidence, SampleCount, and LastUpdated are mandatory across all knowledge objects.

---

# 1. Mission

ATNAS is an offline telemetry intelligence platform for AMS2 and MoTeC.

Goals:
- Capture telemetry
- Preserve raw telemetry permanently
- Reconstruct circuits
- Build behaviour models
- Infer vehicle dynamics tendencies
- Detect anomalies
- Explain performance loss
- Share knowledge without sharing raw telemetry

Constraints:
- No cloud
- No LLM
- No external AI services
- Offline operation only

---

# 2. Core Philosophy

Telemetry
→ Behaviour
→ Observed Physics
→ Performance
→ Knowledge

ATNAS learns from observable outcomes rather than setup values.

---

# 3. Master Architecture

TelemetryEngine
↓
DataQualityEngine
↓
RawDataStore
↓
TrackReconstructor
↓
FeatureEngine
↓
VehicleDynamicsClassifier
↓
ObservedPhysicsEngine
↓
KnowledgeDatabase
↓
PredictionEngine
↓
AnomalyEngine
↓
RaceEngineer

---

# 4. DataQualityEngine

Responsibilities:

- Missing channel detection
- GPS quality validation
- Outlier detection
- Sample interpolation
- Unit validation
- Noise filtering

Outputs:

DataQualityScore
ConfidenceScore

Rule:

Garbage In = Garbage Out

No model training shall occur on datasets below quality thresholds.

---

# 5. Technology Stack

- C++20
- Qt6
- SQLite Embedded
- JSON
- spdlog
- GoogleTest

---

# 6. Core Domain Objects

- Driver
- Car
- Track
- Session
- Lap
- TelemetrySample
- VehicleBehaviourVector
- VehicleFingerprint
- KnowledgeObject

---

# 7. Drivers

Purpose:

Separate vehicle behaviour from driver behaviour.

Drivers Table:

DriverID
DriverName
Alias
CreatedAt

Session references DriverID.

This allows:

- Driver consistency analysis
- Multi-driver comparisons
- Shared databases

---

# 8. Vehicle Behaviour Vector (VBV)

Central system representation.

Normalized 0-100.

Dimensions:

- Rotation Entry
- Rotation Mid
- Rotation Exit
- Traction Exit
- Braking Stability
- High Speed Stability
- Understeer
- Oversteer
- Roll
- Pitch
- Kerb Sensitivity
- Front Tire Utilization
- Rear Tire Utilization

---

# 9. Vehicle Fingerprint

A long-term statistical profile generated from historical VBVs.

Every fingerprint contains:

- Confidence
- SampleCount
- LastUpdated

Mandatory.

---

# 10. Observed Physics Engine

Purpose:

Estimate observable physical tendencies.

The engine does NOT claim direct measurement.

All metrics are behavioural estimates.

Indices:

- Observed Roll Resistance
- Observed Grip Score
- Observed Brake Stability
- Observed Weight Transfer
- Observed Pitch Control
- Observed Chassis Rotation
- Observed Aero Efficiency

Every generated index stores:

- Value
- Confidence
- SampleCount
- LastUpdated

---

# 11. Knowledge Score System

Every knowledge object must contain:

- Confidence
- SampleCount
- LastUpdated

Applies to:

- Track classifications
- Vehicle fingerprints
- Behaviour profiles
- Physics profiles
- Models
- Recommendations

KnowledgeScore =
Confidence × SampleFactor × DataQuality

---

# 12. Prediction Engine

Supported implementations:

- Neural Network
- XGBoost
- Random Forest
- AutoEncoder

Default V1:

XGBoost preferred.

Neural network available as experimental mode.

---

# 13. Neural Model

Minimum:

50 laps = experimental
200 laps = recommended
500 laps = trusted

Architecture:

Input
↓
2N
↓
N
↓
20
↓
Output

---

# 14. Database Schema

Tables:

- Drivers
- Cars
- Tracks
- Sessions
- Laps
- Samples
- Features
- VehicleBehaviourVectors
- PhysicsProfiles
- VehicleFingerprints
- Models
- KnowledgeMetrics

SQLite remains the system of record.

---

# 15. Knowledge Packages

Format:

.atnaspkg

Mandatory:

manifest.json

Fields:

- Version
- CreatedDate
- SampleCount
- Confidence
- PackageType

Never contains raw telemetry.

---

# 16. Knowledge Merge Rules

Priority:

1. Highest Confidence
2. Highest Sample Count
3. Most Recent Update

Merge targets:

- Track knowledge
- Behaviour profiles
- Physics profiles
- Fingerprints
- Models

---

# 17. Anomaly Engine

Detects:

- Grip change
- Tire anomalies
- Suspension anomalies
- Driver behaviour drift
- Mechanical behaviour drift

Every anomaly includes confidence metrics.

---

# 18. RaceEngineer Contract

Output structure:

Problem
Impact
Evidence
Confidence
Hypothesis

Example:

Problem:
Mid-corner understeer

Impact:
0.18s

Evidence:
Minimum speed below reference

Confidence:
84%

Hypothesis:
Insufficient vehicle rotation through apex.

---

# 19. Multithreading

Thread 1:
Telemetry Acquisition

Thread 2:
Data Quality Validation

Thread 3:
Feature Processing

Thread 4:
Database Operations

Thread 5:
Prediction Training

Thread 6:
User Interface

---

# 20. Roadmap

V1:
Capture & Storage

V2:
Track Reconstruction

V3:
VBV & Driver Profiles

V4:
Observed Physics

V5:
Prediction Engine

V6:
Knowledge Sharing

V7:
Setup Correlation Layer (optional future)

If setup files become available:

Behaviour
+
Observed Physics
+
Setup
+
Performance

---d

# 21. Final Mission

Transform telemetry into trustworthy and explainable knowledge.

Telemetry
+
Behaviour
+
Observed Physics
+
Continuous Learning
+
Confidence Metrics
=
Knowledge
