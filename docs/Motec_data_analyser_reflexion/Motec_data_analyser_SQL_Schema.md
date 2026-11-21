# ATNAS SQL Schema

> **SUPERSEDED — do not implement.** Stage 2 introduces **no new persistence layer**; see §9
> of [`Motec_data_analyser_Stage2_Corner_Behaviour_Lap_Tendency.md`](./Motec_data_analyser_Stage2_Corner_Behaviour_Lap_Tendency.md).
> The only file Stage 2 adds is the small per `(car × track × driver)` baselines JSON in §10,
> exe-relative like the existing config files. Raw telemetry stays in the `.ld` files the user
> already owns.

## Tracks
CREATE TABLE Tracks(...);

Fields:
- TrackID INTEGER PK
- TrackHash TEXT UNIQUE
- TrackName TEXT
- TrackLength REAL
- CornerCount INTEGER

## Cars
- CarID PK
- CarName
- VehicleClass

## Sessions
FK -> Tracks
FK -> Cars

## Laps
FK -> Sessions

## Samples
Stores raw telemetry.
Indexes:
- LapID
- Timestamp

## Features
Stores computed features.
Indexes:
- LapID
- FeatureName

## VehicleBehaviourVectors
Stores normalized VBV values.

## PhysicsProfiles
Stores inferred physical indices.

## Models
Stores metadata for .atnasmodel files.

## Migration Strategy
Use SchemaVersion table.
One migration per version.
Rollback scripts mandatory.
