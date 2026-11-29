// NoWave core: umbrella header of the public C++ interface.
#pragma once

#include <nowave/EnergyResponse.h>
#include <nowave/ImpulseResponseSet.h>
#include <nowave/types.h>
#include <nowave/version.h>

#include <nowave/scene/AcousticMaterial.h>
#include <nowave/scene/MaterialLibrary.h>
#include <nowave/scene/RoomMesh.h>
#include <nowave/scene/RoomPresets.h>
#include <nowave/scene/SceneFileLoader.h>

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
