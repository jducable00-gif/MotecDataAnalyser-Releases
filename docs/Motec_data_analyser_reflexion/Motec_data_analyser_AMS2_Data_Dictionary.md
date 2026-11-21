# ATNAS AMS2 Data Dictionary

## Purpose
Mapping between AMS2 Shared Memory and ATNAS telemetry layer.

## Core Channels
- Speed (km/h)
- RPM
- Gear
- Throttle (%)
- Brake (%)
- Clutch (%)

## Dynamics
- Lateral Acceleration (g)
- Longitudinal Acceleration (g)
- Vertical Acceleration (g)
- Roll
- Pitch
- Yaw

## Suspension
- Suspension FL
- Suspension FR
- Suspension RL
- Suspension RR
- Suspension velocity per corner

## Tires
- Tire temperature
- Tire pressure
- Tire wear

## Position
- World Position X
- World Position Y
- Track Position

## Validation Rules
Reject NaN values.
Fill short gaps by interpolation.
Flag channels with >5% missing samples.
