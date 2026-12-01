# Spécifications du Système de Mapping des Données (Motec & Shared Memory)

## 1. Objectif
L'objectif est de découpler la logique d'analyse et de recommandation de la source technique des données. En utilisant un système d'**Alias**, l'application devient agnostique vis-à-vis du simulateur (Profil) et du mode d'acquisition (Live vs Fichier).

## 2. Architecture Conceptuelle

Le système complet suit un flux de données allant de la source brute jusqu'à une recommandation structurée et actionnable.

```mermaid
graph TD
    subgraph "1. Sources"
        A1[Shared Memory - Live]
        A2[Fichiers Motec .ld/.ldx]
    end

    subgraph "2. Couche d'Abstraction (Mapping)"
        B{Couche de Mapping}
        B1[Profil AMS2]
        B2[Profil AC EVO]
    end

    subgraph "3. Intelligence (Diagnostic Engine)"
        C[Rule Registry: Définition des Symptômes]
        D[Recommendation Engine: Évaluation Mathématique]
    end

    subgraph "4. Sortie"
        E[Structured Recommendation Object]
    end

    A1 --> B1
    A1 --> B2
    A2 --> B1
    A2 --> B2
    B1 & B2 --> C
    C --> D
    D --> E
```

Le flux est le suivant : **Sources** $\rightarrow$ **Mapping (Aliases)** $\rightarrow$ **Registry (Symptômes/Causes)** $\rightarrow$ **Engine (Calculs)** $\rightarrow$ **Recommandation**.

## 3. Table de Correspondance (Mapping)

Cette table définit comment chaque **Alias** est résolu selon le profil et la source.

| Alias Application | Type | Unité Standard | Profil AMS2 (Motec) | Profil AMS2 (Live/SM) | Profil AC EVO (Motec) | Profil AC EVO (Live/SM) |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| `Engine_RPM` | Raw | RPM | Engine RPM | `mRpm` | RPMS | `rpms` |
| `Gear` | Raw | - | Gear | `mGear` | GEAR | `gear` |
| `Throttle_Pos` | Raw | % | Throttle Pos | `mThrottle` | THROTTLE | `gas` |
| `Brake_Pos` | Raw | % | Brake Pos | `mBrake` | BRAKE | `brake` |
| `Clutch_Pos` | Raw | % | Clutch Pos | `mClutch` | CLUTCH | `clutch` |
| `Steering_Angle` | Raw | deg / % | Steering Pos | `mSteering` | STEERANGLE | `steerAngle` |
| `Vehicle_Speed` | Raw | km/h | Ground Speed | `mSpeed` | SPEED | `speedKmh` |
| `G_Lat` | Raw | G | G Force Lat | `mLocalAccel[0]` | G_LAT | `accG[0]` |
| `G_Long` | Raw | G | G Force Long | `mLocalAccel[2]` | G_LON | `accG[2]` |
| `Fuel_Level` | Raw | L | Fuel Level | `mFuelLevel` | FUEL | `fuel` |
| `Tyre_Temp_FL` | Raw | °C | Tyre Temp FL | `mTyreTemp[0]` | TYRE_TAIR_LF | `tyreCoreTemp[0]` |
| `Tyre_Press_FL` | Raw | kPa | Tyre Pressure FL | `mTyrePress[0]` | TYRE_PRESS_LF | `wheelsPress[0]` |
| `Rake` | Virtual | cm/mm | (Calculé) | (Calculé) | (Calculé) | (Calculé) |

## 4. Recommandations d'Implémentation

### 4.1 Normalisation des Unités et Types
Les sources ne partagent pas les mêmes unités ni les mêmes types. Le système doit supporter :
- **Types** : `float` (température), `int` (rapport), `bool` (flags ABS/TCS).
- **Conversions** : 
    * Vitesse : $m/s \rightarrow km/h$ ($\times 3.6$).
    * Pression : $psi \rightarrow kPa$ ($\times 6.89476$).
    * Accélération : $m/s^2 \rightarrow G$ ($\div 9.80665$).

### 4.2 Canaux Virtuels (Calculated Values)
Certaines données ne sont pas présentes nativement mais doivent être calculées à partir d'autres alias.
- **Exemple Rake** : `Rake = ((RideHeight_FL + RideHeight_FR)/2) - ((RideHeight_RL + RideHeight_RR)/2)`
- **Implémentation** : Le `DataProvider` doit vérifier si l'alias est de type `Virtual`. Si oui, il exécute la formule associée en récupérant les valeurs des alias dépendants.

### 4.3 Gestion du Temps et Fallbacks
- **Abstraction Temporelle** : Créer un alias `Session_Time` pour uniformiser le temps entre le mode Live (Real-time) et Fichier (Motec Timestamp).
- **Données Manquantes** : Si une donnée est absente pour un profil, le système doit retourner `NaN` ou une valeur sentinelle pour éviter de fausser les analyses.

### 4.4 Configuration Externe (JSON/YAML)
Pour éviter la recompilation à chaque modification de channel, le mapping doit être stocké dans un fichier externe :
```json
{
    "channelMappings": [
        { "alias": "Engine_RPM", "profile": "AMS2", "source": "MOTEC", "channel": "Engine RPM", "unit": "RPM", "sourceUnit": "RPM", "factor": 1.0, "offset": 0.0 },
        { "alias": "Engine_RPM", "profile": "AMS2", "source": "LIVE", "channel": "mRpm", "unit": "RPM", "sourceUnit": "RPM", "factor": 1.0, "offset": 0.0 },
        { "alias": "Engine_RPM", "profile": "EVOM1", "source": "MOTEC", "channel": "RPMS", "unit": "RPM", "sourceUnit": "RPM", "factor": 1.0, "offset": 0.0 },
        { "alias": "Engine_RPM", "profile": "EVOM1", "source": "LIVE", "channel": "rpms", "unit": "RPM", "sourceUnit": "RPM", "factor": 1.0, "offset": 0.0 }
    ]
}
```

The application loads `channelMappings` from `MotecDataAnalyser.mapping.json` beside the executable or from its `config` subfolder. This is the authoritative source for normalized channel names, profile/source mappings, and linear unit conversions; there is no built-in mapping fallback. If the file is missing, invalid, or empty, startup stops rather than silently analyzing partial data. Each entry is keyed by application alias, profile, and source (`MOTEC` or `LIVE`); the source channel is converted with `value * factor + offset`. Entries with the same key replace earlier entries.

Live acquisition still needs a small adapter per simulator to decode its shared-memory layout and publish raw values under the channel names used by this JSON. After that boundary, channels are resolved through the common table-driven feed and analysis consumes normalized `LapStats`, not simulator fields. This file is separate from `MotecDataAnalyser.rules.json` and the thresholds INI, which configure diagnostic rules and numeric thresholds rather than channel data.

The checked-in mapping inventory covers channel names exposed by the supported profiles. Live entries correspond to fields in the relevant shared-memory headers; channels without a direct live equivalent have no fabricated live mapping. Non-linear transformations that the mapping schema cannot express (for example decoding a bitfield) remain in the acquisition adapter.

Raw and virtual entries share the same `channelMappings` array. Raw entries may use `type: "raw"` (omitted `type` is treated as raw for compatibility); virtual entries use `type: "virtual"`. `Rake` uses the `difference_of_averages` operation: it averages `Ride_Height_FL`/`Ride_Height_FR` and subtracts the average of `Ride_Height_RL`/`Ride_Height_RR`. The provider returns no value if any required input is missing. Evo Live exposes front/rear axle heights, so the LapStats bridge supplies each axle value to its two corresponding corner aliases.

### 4.5 Standardisation de l'Indexation des Pneus
Un index standard doit être adopté pour tous les tableaux :
* `0` $\rightarrow$ Front Left (FL) | `1` $\rightarrow$ Front Right (FR)
* `2` $\rightarrow$ Rear Left (RL)  | `3` $\rightarrow$ Rear Right (RR)

### 4.6 Pattern de Code Suggéré (C++)
L'utilisation d'un `DataProvider` permet de masquer la complexité :

```cpp
class DataProvider {
public:
    float getValue(Alias alias) {
        auto mapping = m_mappingTable[m_currentProfile][alias];
        
        if (mapping.type == Type::VIRTUAL) {
            return calculateVirtualValue(mapping.formula);
        }

        float rawValue = (m_mode == Mode::LIVE) 
                         ? m_sharedMemory->read(mapping.liveSource) 
                         : m_motecFile->getChannel(mapping.motecSource);

        return rawValue * mapping.conversionFactor;
    }
private:
    Profile m_currentProfile; 
    Mode m_mode;              
};
```

### 4.7 Lignes non alimentables et marqueurs `VERIFY` (inventaire P1-5)

Le schéma `channelMappings` accepte un booléen optionnel `feed`. Une ligne
`"feed": false` est un simple catalogue : son alias est documenté pour le profil,
mais aucune destination (`sink`) n'existe dans `LiveChannelResolver` et
`ResolvedChannelTable::build()` ne doit pas la signaler comme manquante.
Absence de `feed` = alimentable, donc les fichiers existants gardent leur sens.

État mesuré sur `MotecDataAnalyser.mapping.json` (1039 lignes, harnais
`mapping_sink_parity`, 0 ligne sans destination sur les quatre profils) :

| Marqueur | Lignes | Dont `feed:false` | Dont alimentables |
|---|---|---|---|
| `VERIFY` dans `sourceUnit` | 160 | 156 | 4 |
| `VERIFY` dans `unit` seulement (`Steering_Wheel_Angle_Rad`, PMR) | 1 | 1 | 0 |

Les 161 lignes sont **toutes** dans le profil `PMR`. Aucun autre profil n'en porte.

Les 4 lignes encore alimentables sont `Tyre_Air_Temp_FL/FR/RL/RR`
(`wheels[N].internalAir`, lignes 641/644/647/650). Leur incertitude porte sur
l'unité (`sourceUnit: "VERIFY on first capture"`, `unit: "C"`) et non sur
l'existence du canal : le champ existe dans le paquet UDP `VehicleTelemetry`.
Elles restent alimentables tant que l'unité n'est pas confirmée sur une capture
réelle ; si l'unité s'avère être les kelvins ou un écart, la correction se fait
par `factor`/`offset` sur ces quatre lignes, sans toucher au code.

**Décision : aucune de ces lignes n'est modifiée.** Un canal `VERIFY` n'est pas
un canal calculable, donc aucun canal virtuel ne peut le fournir :
`parseVirtualAlias()` n'accepte que l'opération `difference_of_averages`, et
`Rake` (ligne 476) est la seule ligne virtuelle du fichier. Le champ `sourceUnit`
est analysé dans `RuleConfig.cpp::loadChannelMappings()`, stocké dans
`ChannelMapping` (`MotecSetupAnalyzer.h`) et **lu nulle part** : il sert
uniquement de documentation. Ces marqueurs ne peuvent donc plus « se faire passer
pour des métadonnées vérifiées » côté exécution ; ils ne trompent qu'un lecteur
humain, ce que la présente section corrige.

## 5. Logique de Diagnostic & Recommandations

Une fois les données abstraites via le mapping, elles alimentent la couche d'intelligence du système. Cette couche est composée de deux éléments clés :

### 5.1 Le Registre des Symptômes (`Rule Registry`)
Le registre contient une collection de `RuleSymptom` qui définissent l'expertise métier. Chaque symptôme comprend :
* **ID Unique** : Utilisé par le moteur pour identifier la règle (ex: `tyre_temp_imbalance`).
* **Causes & Poids** : Une liste de causes potentielles associées à un poids ($0.0$ à $1.0$). Cela permet au système d'exprimer l'incertitude (ex: "Camber" est plus probable que "Pressure").
* **Actions Correctives** : Pour chaque cause, une action suggérée et sa direction (`increase`, `decrease`, etc.).
* **Canaux de Validation** : Les alias nécessaires pour confirmer la présence du symptôme.

### 5.2 Le Moteur de Recommandation (`Recommendation Engine`)
Le moteur exécute le calcul mathématique en temps réel sur les données fournies par l'abstraction. Son rôle est de :
1. **Évaluer les conditions** : Comparer les valeurs des alias (ex: `Inner_Temp` vs `Outer_Temp`) à des seuils définis.
2. **Calculer la Confiance (`Confidence Score`)** : Déterminer la force du signal en fonction de l'ampleur du dépassement du seuil et de la qualité/répétabilité des données.
3. **Générer une Recommandation Structurée** : Produire un objet `Recommendation` contenant le symptôme, les preuves textuelles (`evidence`), et les suggestions d'ajustement basées sur le registre.

```cpp
// Exemple de flux logique simplifié
void RecommendationEngine::analyze(const DataProvider& data) {
    double inner = data.getValue("TYRE_TEMP_FL_INNER");
    double outer = data.getValue("TYRE_TEMP_FL_OUTER");
    
    if (std::abs(inner - outer) > threshold) {
        Recommendation rec;
        rec.symptom = "tyre_temp_imbalance";
        rec.confidence = calculateConfidence(...);
        rec.evidence.push_back("Diff: " + std::to_string(inner - outer));
        m_results.push_back(rec);
    }
}
```

## 6. Avantages de cette approche
1. **Lisibilité** : Le code d'analyse utilise `Engine_RPM` au lieu de variables cryptiques comme `mRpm`.
2. **Flexibilité** : Un nouvel adaptateur d'acquisition publie les canaux bruts; leurs alias et conversions sont déclarés dans la table de mapping, sans introduire de logique spécifique au simulateur dans l'analyse.
3. **Robustesse** : Les erreurs de conversion d'unités sont centralisées et traitées une seule fois à l'entrée des données.
4. **Intelligence Découplée** : La logique métier (les règles) est séparée de la technique (le mapping), permettant de modifier les seuils ou les causes sans toucher au code d'acquisition.
