# ATNAS API Contracts

> **SUPERSEDED — do not implement.** Replaced by §5, §7 and §8 of
> [`Motec_data_analyser_Stage2_Corner_Behaviour_Lap_Tendency.md`](./Motec_data_analyser_Stage2_Corner_Behaviour_Lap_Tendency.md).
> `INeuralEngine`, `IKnowledgeManager` and the fingerprint/physics-profile interfaces are not
> requirements. `IFeatureEngine::BuildCornerFeatures()` is the one idea carried forward, as
> the corner-scoped accumulators in §5.3.

## ITelemetryProvider
ReadNextSample()
Reset()

## IFeatureEngine
BuildLapFeatures()
BuildCornerFeatures()

## IDynamicsClassifier
GenerateVBV()
GenerateFingerprint()

## IPhysicsInference
BuildPhysicsProfile()

## INeuralEngine
Train()
Predict()
SaveModel()
LoadModel()

## IKnowledgeManager
ImportPackage()
ExportPackage()
MergeKnowledge()

## IRaceEngineer
AnalyzeLap()
AnalyzeSession()
GenerateReport()
