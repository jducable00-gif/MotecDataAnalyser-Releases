# ATNAS Math Model Specification

> **SUPERSEDED — do not implement.** Replaced by §7 of
> [`Motec_data_analyser_Stage2_Corner_Behaviour_Lap_Tendency.md`](./Motec_data_analyser_Stage2_Corner_Behaviour_Lap_Tendency.md),
> which defines the corner metrics against channels the app actually has.
> Note in particular: the `normalised = (x-min)/(max-min)` min/max normalisation below is
> **self-referential** when only the driver's own laps are available, and is not used.
> Stage 2 compares against a within-session, per-corner-class baseline instead.

## Purpose
Mathematical definitions for telemetry normalization, VBV generation and inferred physics.

## Normalization
normalized=(x-min)/(max-min)
clamped 0..100

## Vehicle Behaviour Vector (VBV)
RotationEntry=f(yaw_response, steering_input, corner_radius)
RotationMid=f(yaw_rate, lat_g, steering_stability)
RotationExit=f(exit_yaw, throttle_application)
TractionExit=f(throttle, wheel_accel, exit_speed_gain)
Understeer=f(steering_demand-yaw_response)
Oversteer=f(yaw_excess+correction_input)

## Roll Stiffness Index
RSI = abs(lat_g) / max(left_right_susp_delta,0.001)

## Mechanical Grip Index
MGI=(0.4*min_speed_score)+(0.4*exit_speed_score)+(0.2*lat_g_score)

## Chassis Rotation Index
CRI=yaw_rate/max(steering_input,0.01)

## Brake Stability Index
BSI=100-(steering_correction_rate+oscillation_score)

## Confidence
confidence = sample_count_weight * model_accuracy * feature_quality
