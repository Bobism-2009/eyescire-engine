/* The part of Filament's material compiler the renderer asks for its shaders,
   without the compiler: in a web game every shader is ready made, and only
   its name is looked up (build_package_keyed). */

#pragma once

#include <backend/DriverEnums.h>
#include <filament/MaterialEnums.h>

namespace filamat {

struct MaterialBuilder {
    enum class Platform { DESKTOP, MOBILE, ALL };
    enum class TargetApi { OPENGL = 1 };
    enum class Optimization { NONE, PREPROCESSOR, SIZE, PERFORMANCE };
    enum class Variable { CUSTOM0, CUSTOM1, CUSTOM2, CUSTOM3, CUSTOM4 };
    enum class VariableQualifier { DEFAULT, FLAT };
    using ReflectionMode = filament::ReflectionMode;
    using RefractionMode = filament::RefractionMode;
    using RefractionType = filament::RefractionType;
    using SpecularAmbientOcclusion = filament::SpecularAmbientOcclusion;
    using UniformType = filament::backend::UniformType;
    using SamplerType = filament::backend::SamplerType;
    using SamplerFormat = filament::backend::SamplerFormat;
    using ParameterPrecision = filament::backend::Precision;
    using ConstantType = filament::backend::ConstantType;
    using Shading = filament::Shading;
    using BlendingMode = filament::BlendingMode;
    using CullingMode = filament::backend::CullingMode;
    using VertexDomain = filament::VertexDomain;

    static void init() {}
    static void shutdown() {}

#define ES_STUB(name) template <class... T> MaterialBuilder& name(T&&...) { return *this; }
    ES_STUB(name) ES_STUB(shading) ES_STUB(blending) ES_STUB(culling) ES_STUB(doubleSided) ES_STUB(depthWrite)
    ES_STUB(depthCulling) ES_STUB(colorWrite) ES_STUB(vertexDomain) ES_STUB(platform) ES_STUB(shadowFarAttenuation)
    ES_STUB(targetApi) ES_STUB(optimization) ES_STUB(material) ES_STUB(materialVertex) ES_STUB(parameter) ES_STUB(variable)
    ES_STUB(require) ES_STUB(reflectionMode) ES_STUB(refractionMode) ES_STUB(refractionType) ES_STUB(featureLevel)
    ES_STUB(specularAmbientOcclusion) ES_STUB(customSurfaceShading) ES_STUB(maskThreshold) ES_STUB(alphaToCoverage)
    ES_STUB(transparentShadow) ES_STUB(variantFilter) ES_STUB(instanced) ES_STUB(postLightingBlending) ES_STUB(multiBounceAmbientOcclusion)
    ES_STUB(specularAntiAliasing) ES_STUB(clearCoatIorChange) ES_STUB(flipUV) ES_STUB(materialDomain) ES_STUB(transparencyMode)
    ES_STUB(constant) ES_STUB(shaderDefine)
    ES_STUB(shadowMultiplier) ES_STUB(linearFog) ES_STUB(quality)
#undef ES_STUB
};

} // namespace filamat
