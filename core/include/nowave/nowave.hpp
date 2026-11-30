// NoWave core: umbrella header of the public C++ interface.
#pragma once

#include <nowave/EnergyResponse.h>
#include <nowave/ImpulseResponseSet.h>
#include <nowave/types.h>
#include <nowave/version.h>

#include <nowave/material/AcousticMaterial.h>
#include <nowave/material/Diagnostics.h>
#include <nowave/material/MaterialClass.h>
#include <nowave/material/MaterialDefinition.h>
#include <nowave/material/MaterialJson.h>
#include <nowave/material/MaterialLibrary.h>
#include <nowave/material/PbrEstimator.h>

#include <nowave/scene/PathPolicy.h>
#include <nowave/scene/RoomMesh.h>
#include <nowave/scene/SceneFileLoader.h>

#include <nowave/generator/FurnitureCatalog.h>
#include <nowave/generator/GeneratorLimits.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneDocument.h>
#include <nowave/generator/SceneEdit.h>
#include <nowave/generator/SceneJson.h>

#include <nowave/sim/Devices.h>
#include <nowave/sim/EmitterLayout.h>
#include <nowave/sim/RaySegment.h>

#include <nowave/synthesis/IrLength.h>
#include <nowave/synthesis/IrSynthesizer.h>
#include <nowave/synthesis/LevelNormalizer.h>

#include <nowave/convolution/Convolver.h>
#include <nowave/convolution/KernelSet.h>

#include <nowave/engine/Engine.h>
#include <nowave/engine/EngineConfig.h>
