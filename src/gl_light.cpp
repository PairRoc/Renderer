#include "gl_local.h"
#include "adaptive_flashlight.h"
#include "bsp_light_import.h"
#include "cubemap_shadow_gl.h"
#include "pm_defs.h"
#include <sstream>
#include <unordered_map>

cvar_t* r_deferred_lighting = nullptr;

static cvar_t*                                     s_AutomaticMapShadows = nullptr;
static std::shared_ptr<CDynamicLight>              s_AutomaticSun;
static std::vector<std::shared_ptr<CDynamicLight>> s_AutomaticLocalLights;

MapConVar* r_deferred_lightmap_pow   = nullptr;
MapConVar* r_deferred_lightmap_scale = nullptr;

MapConVar* r_flashlight_enable       = nullptr;
MapConVar* r_flashlight_ambient      = nullptr;
MapConVar* r_flashlight_diffuse      = nullptr;
MapConVar* r_flashlight_specular     = nullptr;
MapConVar* r_flashlight_specularpow  = nullptr;
MapConVar* r_flashlight_attachment   = nullptr;
MapConVar* r_flashlight_distance     = nullptr;
MapConVar* r_flashlight_min_distance = nullptr;
MapConVar* r_flashlight_cone_degree  = nullptr;

static cvar_t*                        s_AdaptiveFlashlightEnabled = nullptr;
static AdaptiveFlashlight::Tracker    s_AdaptiveFlashlightTracker;
static std::shared_ptr<CDynamicLight> s_AdaptiveFlashlight;

MapConVar* r_dynlight_ambient     = nullptr;
MapConVar* r_dynlight_diffuse     = nullptr;
MapConVar* r_dynlight_specular    = nullptr;
MapConVar* r_dynlight_specularpow = nullptr;

cvar_t*    r_ssr                  = nullptr;
MapConVar* r_ssr_ray_step         = nullptr;
MapConVar* r_ssr_iter_count       = nullptr;
MapConVar* r_ssr_distance_bias    = nullptr;
MapConVar* r_ssr_exponential_step = nullptr;
MapConVar* r_ssr_adaptive_step    = nullptr;
MapConVar* r_ssr_binary_search    = nullptr;
MapConVar* r_ssr_fade             = nullptr;

bool r_draw_gbuffer = false;

int    gbuffer_mask                           = -1;
GLuint gbuffer_attachments[GBUFFER_INDEX_MAX] = {0};
int    gbuffer_attachment_count               = 0;

GLuint r_sphere_vbo = 0;
GLuint r_sphere_ebo = 0;
GLuint r_sphere_vao = 0;
GLuint r_cone_vbo   = 0;
GLuint r_cone_vao   = 0;

GLuint      r_flashlight_cone_texture = 0;
std::string r_flashlight_cone_texture_name;

/*
	Purpose: Map dynamic lights from cl_dlights to array of CDynamicLight
*/
std::vector<std::shared_ptr<CDynamicLight>> g_EngineDynamicLights;

/*
	Purpose: Stores "light_dynamic" from "[mapname]_entity.txt"
*/
std::vector<std::shared_ptr<CDynamicLight>> g_BSPDynamicLights;

/*
	Purpose: visible dynamic lights current frame
*/
std::vector<CVisibleDynamicLightEntry> g_VisibleDynamicLights;

std::unordered_map<program_state_t, dfinal_program_t> g_DFinalProgramTable;

std::unordered_map<program_state_t, dlight_program_t> g_DLightProgramTable;

static void R_ResolveDFinalProgram(program_state_t state, dfinal_program_t* progOutput, bool prewarm)
{
    dfinal_program_t prog = {0};

    auto itor = g_DFinalProgramTable.find(state);
    if (itor == g_DFinalProgramTable.end())
    {
        std::stringstream defs;

        if (state & DFINAL_LINEAR_FOG_ENABLED)
            defs << "#define LINEAR_FOG_ENABLED\n";

        if (state & DFINAL_EXP_FOG_ENABLED)
            defs << "#define EXP_FOG_ENABLED\n";

        if (state & DFINAL_EXP2_FOG_ENABLED)
            defs << "#define EXP2_FOG_ENABLED\n";

        if (state & DFINAL_SKY_FOG_ENABLED)
            defs << "#define SKY_FOG_ENABLED\n";

        if (state & DFINAL_SSR_ENABLED)
            defs << "#define SSR_ENABLED\n";

        if (state & DFINAL_SSR_ADAPTIVE_STEP_ENABLED)
            defs << "#define SSR_ADAPTIVE_STEP_ENABLED\n";

        if (state & DFINAL_SSR_EXPONENTIAL_STEP_ENABLED)
            defs << "#define SSR_EXPONENTIAL_STEP_ENABLED\n";

        if (state & DFINAL_SSR_BINARY_SEARCH_ENABLED)
            defs << "#define SSR_BINARY_SEARCH_ENABLED\n";

        if (state & DFINAL_LINEAR_FOG_SHIFT_ENABLED)
            defs << "#define LINEAR_FOG_SHIFT_ENABLED\n";

        auto def = defs.str();

        CCompileShaderArgs args;
        args.vsfile   = "renderer\\shader\\fullscreentriangle.vert.glsl";
        args.fsfile   = "renderer\\shader\\dfinal_shader.frag.glsl";
        args.vsdefine = def.c_str();
        args.fsdefine = def.c_str();

        auto ticket = GL_RequestShaderVariant(&args, "DFinal", state, prewarm, [state](GLuint program) {
            dfinal_program_t prog = {};
            prog.program          = program;
            if (prog.program)
            {
                SHADER_UNIFORM(prog, u_ssrRayStep, "u_ssrRayStep");
                SHADER_UNIFORM(prog, u_ssrIterCount, "u_ssrIterCount");
                SHADER_UNIFORM(prog, u_ssrDistanceBias, "u_ssrDistanceBias");
                SHADER_UNIFORM(prog, u_ssrFade, "u_ssrFade");
            }

            g_DFinalProgramTable[state] = prog;
        });

        if (prewarm)
            return;

        GL_RequireShaderVariant(ticket);
        prog = g_DFinalProgramTable.at(state);
    }
    else
    {
        prog = itor->second;
    }

    if (prewarm)
        return;

    if (prog.program)
    {
        GL_UseProgram(prog.program);

        if (prog.u_ssrRayStep != -1)
        {
            glUniform1f(prog.u_ssrRayStep, r_ssr_ray_step->GetValue());
        }

        if (prog.u_ssrIterCount != -1)
        {
            glUniform1i(prog.u_ssrIterCount, r_ssr_iter_count->GetValue());
        }

        if (prog.u_ssrDistanceBias != -1)
        {
            glUniform1f(prog.u_ssrDistanceBias, r_ssr_distance_bias->GetValue());
        }

        if (prog.u_ssrFade != -1)
        {
            glUniform2f(prog.u_ssrFade, r_ssr_fade->GetValues()[0], r_ssr_fade->GetValues()[1]);
        }

        if (progOutput)
            *progOutput = prog;
    }
    else
    {
        Sys_Error("R_UseDFinalProgram: Failed to load program!");
    }
}

void R_UseDFinalProgram(program_state_t state, dfinal_program_t* output)
{
    R_ResolveDFinalProgram(state, output, false);
}

void R_RequestDFinalProgramState(program_state_t state)
{
    R_ResolveDFinalProgram(state, nullptr, true);
}

void R_ClearDFinalProgramStates(void)
{
    g_DFinalProgramTable.clear();
}

const program_state_mapping_t s_DFinalProgramStateName[] = {
    {DFINAL_LINEAR_FOG_ENABLED, "DFINAL_LINEAR_FOG_ENABLED"},
    {DFINAL_EXP_FOG_ENABLED, "DFINAL_EXP_FOG_ENABLED"},
    {DFINAL_EXP2_FOG_ENABLED, "DFINAL_EXP2_FOG_ENABLED"},
    {DFINAL_SKY_FOG_ENABLED, "DFINAL_SKY_FOG_ENABLED"},
    {DFINAL_SSR_ENABLED, "DFINAL_SSR_ENABLED"},
    {DFINAL_SSR_ADAPTIVE_STEP_ENABLED, "DFINAL_SSR_ADAPTIVE_STEP_ENABLED"},
    {DFINAL_SSR_EXPONENTIAL_STEP_ENABLED, "DFINAL_SSR_EXPONENTIAL_STEP_ENABLED"},
    {DFINAL_SSR_BINARY_SEARCH_ENABLED, "DFINAL_SSR_BINARY_SEARCH_ENABLED"},
    {DFINAL_LINEAR_FOG_SHIFT_ENABLED, "DFINAL_LINEAR_FOG_SHIFT_ENABLED"},
};

void R_SaveDFinalProgramStates(void)
{
    std::vector<program_state_t> states;
    for (auto& p : g_DFinalProgramTable)
    {
        states.emplace_back(p.first);
    }
    R_SaveProgramStatesCaches("renderer/shader/dfinal_cache.txt", states, s_DFinalProgramStateName, _ARRAYSIZE(s_DFinalProgramStateName));
}

void R_LoadDFinalProgramStates(void)
{
    R_LoadProgramStateCaches("renderer/shader/dfinal_cache.txt", s_DFinalProgramStateName, _ARRAYSIZE(s_DFinalProgramStateName), [](program_state_t state) {
        R_RequestDFinalProgramState(state);
    });
}

static void R_ResolveDLightProgram(program_state_t state, dlight_program_t* progOutput, bool prewarm)
{
    dlight_program_t prog = {0};

    auto itor = g_DLightProgramTable.find(state);
    if (itor == g_DLightProgramTable.end())
    {
        std::stringstream defs;

        // #define DLIGHT_SPOT_ENABLED								0x1ull
        // #define DLIGHT_POINT_ENABLED							0x2ull
        // #define DLIGHT_VOLUME_ENABLED							0x4ull
        // #define DLIGHT_CONE_TEXTURE_ENABLED						0x8ull
        // #define DLIGHT_DIRECTIONAL_ENABLED						0x10ull
        // #define DLIGHT_STATIC_SHADOW_TEXTURE_ENABLED			0x20ull
        // #define DLIGHT_DYNAMIC_SHADOW_TEXTURE_ENABLED			0x40ull
        // #define DLIGHT_STATIC_CUBEMAP_SHADOW_TEXTURE_ENABLED	0x80ull
        // #define DLIGHT_DYNAMIC_CUBEMAP_SHADOW_TEXTURE_ENABLED	0x100ull
        // #define DLIGHT_CSM_SHADOW_TEXTURE_ENABLED				0x200ull
        // #define DLIGHT_PCF_ENABLED								0x400ull

        if (state & DLIGHT_SPOT_ENABLED)
            defs << "#define SPOT_ENABLED\n";

        if (state & DLIGHT_POINT_ENABLED)
            defs << "#define POINT_ENABLED\n";

        if (state & DLIGHT_VOLUME_ENABLED)
            defs << "#define VOLUME_ENABLED\n";

        if (state & DLIGHT_CONE_TEXTURE_ENABLED)
            defs << "#define CONE_TEXTURE_ENABLED\n";

        if (state & DLIGHT_DIRECTIONAL_ENABLED)
            defs << "#define DIRECTIONAL_ENABLED\n";

        if (state & DLIGHT_STATIC_SHADOW_TEXTURE_ENABLED)
            defs << "#define STATIC_SHADOW_TEXTURE_ENABLED\n";

        if (state & DLIGHT_DYNAMIC_SHADOW_TEXTURE_ENABLED)
            defs << "#define DYNAMIC_SHADOW_TEXTURE_ENABLED\n";

        if (state & DLIGHT_STATIC_CUBEMAP_SHADOW_TEXTURE_ENABLED)
            defs << "#define STATIC_CUBEMAP_SHADOW_TEXTURE_ENABLED\n";

        if (state & DLIGHT_DYNAMIC_CUBEMAP_SHADOW_TEXTURE_ENABLED)
            defs << "#define DYNAMIC_CUBEMAP_SHADOW_TEXTURE_ENABLED\n";

        if (state & DLIGHT_CSM_SHADOW_TEXTURE_ENABLED)
            defs << "#define CSM_SHADOW_TEXTURE_ENABLED\n";

        if (state & DLIGHT_PCF_ENABLED)
            defs << "#define PCF_ENABLED\n";

        if (state & DLIGHT_BAKED_SUN_SHADOW_ENABLED)
            defs << "#define BAKED_SUN_SHADOW_ENABLED\n";

        auto def = defs.str();

        CCompileShaderArgs args;
        args.vsfile   = "renderer\\shader\\dlight_shader.vert.glsl";
        args.fsfile   = "renderer\\shader\\dlight_shader.frag.glsl";
        args.vsdefine = def.c_str();
        args.fsdefine = def.c_str();

        auto ticket = GL_RequestShaderVariant(&args, "DLight", state, prewarm, [state](GLuint program) {
            dlight_program_t prog = {};
            prog.program          = program;
            if (prog.program)
            {
                // int program;
                // int u_lightdir;
                // int u_lightright;
                // int u_lightup;
                // int u_lightpos;
                // int u_lightcolor;
                // int u_lightcone;
                // int u_lightradius;
                // int u_lightambient;
                // int u_lightdiffuse;
                // int u_lightspecular;
                // int u_lightspecularpow;
                // int u_lightSize;
                // int u_modelmatrix;
                // int u_staticShadowTexel;
                // int u_staticShadowMatrix;
                // int u_dynamicShadowTexel;
                // int u_dynamicShadowMatrix;
                // int u_staticCubemapShadowTexel;
                // int u_dynamicCubemapShadowTexel;
                // int u_csmMatrices;
                // int u_csmDistances;
                // int u_csmTexel;

                SHADER_UNIFORM(prog, u_lightdir, "u_lightdir");
                SHADER_UNIFORM(prog, u_lightright, "u_lightright");
                SHADER_UNIFORM(prog, u_lightup, "u_lightup");
                SHADER_UNIFORM(prog, u_lightpos, "u_lightpos");
                SHADER_UNIFORM(prog, u_lightcolor, "u_lightcolor");
                SHADER_UNIFORM(prog, u_lightcone, "u_lightcone");
                SHADER_UNIFORM(prog, u_lightradius, "u_lightradius");
                SHADER_UNIFORM(prog, u_lightambient, "u_lightambient");
                SHADER_UNIFORM(prog, u_lightdiffuse, "u_lightdiffuse");
                SHADER_UNIFORM(prog, u_lightspecular, "u_lightspecular");
                SHADER_UNIFORM(prog, u_lightspecularpow, "u_lightspecularpow");
                SHADER_UNIFORM(prog, u_lightSize, "u_lightSize");
                SHADER_UNIFORM(prog, u_modelmatrix, "u_modelmatrix");
                SHADER_UNIFORM(prog, u_staticShadowTexel, "u_staticShadowTexel");
                SHADER_UNIFORM(prog, u_staticShadowMatrix, "u_staticShadowMatrix");
                SHADER_UNIFORM(prog, u_dynamicShadowTexel, "u_dynamicShadowTexel");
                SHADER_UNIFORM(prog, u_dynamicShadowMatrix, "u_dynamicShadowMatrix");
                SHADER_UNIFORM(prog, u_staticCubemapShadowTexel, "u_staticCubemapShadowTexel");
                SHADER_UNIFORM(prog, u_dynamicCubemapShadowTexel, "u_dynamicCubemapShadowTexel");
                SHADER_UNIFORM(prog, u_csmMatrices, "u_csmMatrices");
                SHADER_UNIFORM(prog, u_csmDistances, "u_csmDistances");
                SHADER_UNIFORM(prog, u_csmTexel, "u_csmTexel");
            }

            g_DLightProgramTable[state] = prog;
        });

        if (prewarm)
            return;

        GL_RequireShaderVariant(ticket);
        prog = g_DLightProgramTable.at(state);
    }
    else
    {
        prog = itor->second;
    }

    if (prewarm)
        return;

    if (prog.program)
    {
        GL_UseProgram(prog.program);

        if (progOutput)
            *progOutput = prog;
    }
    else
    {
        Sys_Error("R_UseDLightProgram: Failed to load program!");
    }
}

void R_UseDLightProgram(program_state_t state, dlight_program_t* output)
{
    R_ResolveDLightProgram(state, output, false);
}

void R_RequestDLightProgramState(program_state_t state)
{
    R_ResolveDLightProgram(state, nullptr, true);
}

void R_ClearDLightProgramStates(void)
{
    g_DLightProgramTable.clear();
}

// #define DLIGHT_SPOT_ENABLED								0x1ull
// #define DLIGHT_POINT_ENABLED								0x2ull
// #define DLIGHT_VOLUME_ENABLED							0x4ull
// #define DLIGHT_CONE_TEXTURE_ENABLED						0x8ull
// #define DLIGHT_DIRECTIONAL_ENABLED						0x10ull
// #define DLIGHT_STATIC_SHADOW_TEXTURE_ENABLED				0x20ull
// #define DLIGHT_DYNAMIC_SHADOW_TEXTURE_ENABLED			0x40ull
// #define DLIGHT_STATIC_CUBEMAP_SHADOW_TEXTURE_ENABLED		0x80ull
// #define DLIGHT_DYNAMIC_CUBEMAP_SHADOW_TEXTURE_ENABLED	0x100ull
// #define DLIGHT_CSM_SHADOW_TEXTURE_ENABLED				0x200ull
// #define DLIGHT_PCF_ENABLED								0x400ull
// #define DLIGHT_PCSS_ENABLED								0x800ull

const program_state_mapping_t s_DLightProgramStateName[] = {
    {DLIGHT_SPOT_ENABLED, "DLIGHT_SPOT_ENABLED"},
    {DLIGHT_POINT_ENABLED, "DLIGHT_POINT_ENABLED"},
    {DLIGHT_VOLUME_ENABLED, "DLIGHT_VOLUME_ENABLED"},
    {DLIGHT_CONE_TEXTURE_ENABLED, "DLIGHT_CONE_TEXTURE_ENABLED"},
    {DLIGHT_DIRECTIONAL_ENABLED, "DLIGHT_DIRECTIONAL_ENABLED"},
    {DLIGHT_STATIC_SHADOW_TEXTURE_ENABLED, "DLIGHT_STATIC_SHADOW_TEXTURE_ENABLED"},
    {DLIGHT_DYNAMIC_SHADOW_TEXTURE_ENABLED, "DLIGHT_DYNAMIC_SHADOW_TEXTURE_ENABLED"},
    {DLIGHT_STATIC_CUBEMAP_SHADOW_TEXTURE_ENABLED, "DLIGHT_STATIC_CUBEMAP_SHADOW_TEXTURE_ENABLED"},
    {DLIGHT_DYNAMIC_CUBEMAP_SHADOW_TEXTURE_ENABLED, "DLIGHT_DYNAMIC_CUBEMAP_SHADOW_TEXTURE_ENABLED"},
    {DLIGHT_CSM_SHADOW_TEXTURE_ENABLED, "DLIGHT_CSM_SHADOW_TEXTURE_ENABLED"},
    {DLIGHT_PCF_ENABLED, "DLIGHT_PCF_ENABLED"},
    {DLIGHT_BAKED_SUN_SHADOW_ENABLED, "DLIGHT_BAKED_SUN_SHADOW_ENABLED"},
};

void R_SaveDLightProgramStates(void)
{
    std::vector<program_state_t> states;
    for (auto& p : g_DLightProgramTable)
    {
        states.emplace_back(p.first);
    }
    R_SaveProgramStatesCaches("renderer/shader/dlight_cache.txt", states, s_DLightProgramStateName, _ARRAYSIZE(s_DLightProgramStateName));
}

void R_LoadDLightProgramStates(void)
{
    R_LoadProgramStateCaches("renderer/shader/dlight_cache.txt", s_DLightProgramStateName, _ARRAYSIZE(s_DLightProgramStateName), [](program_state_t state) {
        R_RequestDLightProgramState(state);
    });
}

void R_ShutdownLight(void)
{
    g_BSPDynamicLights.clear();
    R_ClearAutomaticMapLights();
    g_EngineDynamicLights.clear();
    g_VisibleDynamicLights.clear();
    s_AdaptiveFlashlight.reset();
    R_ResetAdaptiveFlashlight();

    g_DFinalProgramTable.clear();
    g_DLightProgramTable.clear();

    if (r_sphere_vbo)
    {
        GL_DeleteBuffer(r_sphere_vbo);
        r_sphere_vbo = NULL;
    }

    if (r_sphere_ebo)
    {
        GL_DeleteBuffer(r_sphere_ebo);
        r_sphere_ebo = NULL;
    }

    if (r_cone_vbo)
    {
        GL_DeleteBuffer(r_cone_vbo);
        r_cone_vbo = NULL;
    }
}

GLuint R_GetEmptyVAO()
{
    return r_empty_vao;
}

void R_InitLight(void)
{
    r_empty_vao = GL_GenVAO();

    r_deferred_lighting   = gEngfuncs.pfnRegisterVariable("r_deferred_lighting", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    s_AutomaticMapShadows = gEngfuncs.pfnRegisterVariable("r_shadow_auto_map", "0", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);

    r_deferred_lightmap_pow   = R_RegisterMapCvar("r_deferred_lightmap_pow", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_deferred_lightmap_scale = R_RegisterMapCvar("r_deferred_lightmap_scale", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);

    /*
		Affects legacy dynamic lights
	*/
    r_dynlight_ambient     = R_RegisterMapCvar("r_dynlight_ambient", "0.2", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_dynlight_diffuse     = R_RegisterMapCvar("r_dynlight_diffuse", "0.4", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_dynlight_specular    = R_RegisterMapCvar("r_dynlight_specular", "1.0", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_dynlight_specularpow = R_RegisterMapCvar("r_dynlight_specularpow", "10", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);

    /*
		Affects flashlight
	*/
    r_flashlight_enable         = R_RegisterMapCvar("r_flashlight_enable", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_flashlight_ambient        = R_RegisterMapCvar("r_flashlight_ambient", "0.0", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_flashlight_diffuse        = R_RegisterMapCvar("r_flashlight_diffuse", "0.5", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_flashlight_specular       = R_RegisterMapCvar("r_flashlight_specular", "2", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_flashlight_specularpow    = R_RegisterMapCvar("r_flashlight_specularpow", "10", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_flashlight_attachment     = R_RegisterMapCvar("r_flashlight_attachment", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_flashlight_distance       = R_RegisterMapCvar("r_flashlight_distance", "2000", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_flashlight_min_distance   = R_RegisterMapCvar("r_flashlight_min_distance", "10", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_flashlight_cone_degree    = R_RegisterMapCvar("r_flashlight_cone_degree", "50", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    s_AdaptiveFlashlightEnabled = gEngfuncs.pfnRegisterVariable("r_flashlight_auto", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);

    r_ssr                  = gEngfuncs.pfnRegisterVariable("r_ssr", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_ssr_ray_step         = R_RegisterMapCvar("r_ssr_ray_step", "5.0", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_ssr_iter_count       = R_RegisterMapCvar("r_ssr_iter_count", "64", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_ssr_distance_bias    = R_RegisterMapCvar("r_ssr_distance_bias", "0.2", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_ssr_adaptive_step    = R_RegisterMapCvar("r_ssr_adaptive_step", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_ssr_exponential_step = R_RegisterMapCvar("r_ssr_exponential_step", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_ssr_binary_search    = R_RegisterMapCvar("r_ssr_binary_search", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL);
    r_ssr_fade             = R_RegisterMapCvar("r_ssr_fade", "0.8 1.0", FCVAR_ARCHIVE | FCVAR_CLIENTDLL, 2);

#define X_SEGMENTS 64
#define Y_SEGMENTS 64

    std::vector<float> sphereVertices;
    std::vector<int>   sphereIndices;

    for (int y = 0; y <= Y_SEGMENTS; y++)
    {
        for (int x = 0; x <= X_SEGMENTS; x++)
        {
            float xSegment = (float)x / (float)X_SEGMENTS;
            float ySegment = (float)y / (float)Y_SEGMENTS;
            float xPos     = std::cos(xSegment * 2.0f * M_PI) * std::sin(ySegment * M_PI);
            float yPos     = std::cos(ySegment * M_PI);
            float zPos     = std::sin(xSegment * 2.0f * M_PI) * std::sin(ySegment * M_PI);
            sphereVertices.push_back(xPos);
            sphereVertices.push_back(yPos);
            sphereVertices.push_back(zPos);
        }
    }

    for (int i = 0; i < Y_SEGMENTS; i++)
    {
        for (int j = 0; j < X_SEGMENTS; j++)
        {
            sphereIndices.push_back(i * (X_SEGMENTS + 1) + j);
            sphereIndices.push_back((i + 1) * (X_SEGMENTS + 1) + j);
            sphereIndices.push_back((i + 1) * (X_SEGMENTS + 1) + j + 1);
            sphereIndices.push_back(i * (X_SEGMENTS + 1) + j);
            sphereIndices.push_back((i + 1) * (X_SEGMENTS + 1) + j + 1);
            sphereIndices.push_back(i * (X_SEGMENTS + 1) + j + 1);
        }
    }

    r_sphere_vbo = GL_GenBuffer();
    GL_UploadDataToVBOStaticDraw(r_sphere_vbo, sphereVertices.size() * sizeof(float), sphereVertices.data());

    r_sphere_ebo = GL_GenBuffer();
    GL_UploadDataToVBOStaticDraw(r_sphere_ebo, sphereIndices.size() * sizeof(int), sphereIndices.data());

    r_sphere_vao = GL_GenVAO();

    GL_BindStatesForVAO(r_sphere_vao, r_sphere_vbo, r_sphere_ebo,
                        []() {
                            glEnableVertexAttribArray(0);
                            glVertexAttribPointer(0, 3, GL_FLOAT, false, 0, 0);
                        });

    std::vector<float> coneVertices;

    for (int x = 0; x < X_SEGMENTS; x++)
    {
        float xSegment  = (float)x / (float)X_SEGMENTS;
        float xSegment2 = (float)(x + 1) / (float)X_SEGMENTS;

        //cone tri
        {
            coneVertices.push_back(0);
            coneVertices.push_back(0);
            coneVertices.push_back(0);

            float xPos2 = 1.0;
            float yPos2 = std::sin(xSegment2 * 2.0f * M_PI);
            float zPos2 = std::cos(xSegment2 * 2.0f * M_PI);
            coneVertices.push_back(xPos2);
            coneVertices.push_back(yPos2);
            coneVertices.push_back(zPos2);

            float xPos = 1.0;
            float yPos = std::sin(xSegment * 2.0f * M_PI);
            float zPos = std::cos(xSegment * 2.0f * M_PI);
            coneVertices.push_back(xPos);
            coneVertices.push_back(yPos);
            coneVertices.push_back(zPos);
        }

        //circle tri
        {
            coneVertices.push_back(1.0);
            coneVertices.push_back(0);
            coneVertices.push_back(0);

            float xPos = 1.0;
            float yPos = std::sin(xSegment * 2.0f * M_PI);
            float zPos = std::cos(xSegment * 2.0f * M_PI);
            coneVertices.push_back(xPos);
            coneVertices.push_back(yPos);
            coneVertices.push_back(zPos);

            float xPos2 = 1.0;
            float yPos2 = std::sin(xSegment2 * 2.0f * M_PI);
            float zPos2 = std::cos(xSegment2 * 2.0f * M_PI);
            coneVertices.push_back(xPos2);
            coneVertices.push_back(yPos2);
            coneVertices.push_back(zPos2);
        }
    }

    r_cone_vbo = GL_GenBuffer();
    GL_UploadDataToVBOStaticDraw(r_cone_vbo, coneVertices.size() * sizeof(float), coneVertices.data());

    r_cone_vao = GL_GenVAO();

    GL_BindStatesForVAO(r_cone_vao, r_cone_vbo, 0,
                        []() {
                            glEnableVertexAttribArray(0);
                            glVertexAttribPointer(0, 3, GL_FLOAT, false, 0, 0);
                        });

    r_draw_gbuffer = false;
}

void R_LoadLightResources()
{
    R_ResetAdaptiveFlashlight();
    s_AdaptiveFlashlight.reset();

    if (!r_flashlight_cone_texture_name.empty())
    {
        gl_loadtexture_result_t loadResult;

        if (R_LoadTextureFromFile(r_flashlight_cone_texture_name.c_str(), r_flashlight_cone_texture_name.c_str(), GLT_WORLD, true, GL_CLAMP_TO_EDGE, &loadResult))
        {
            r_flashlight_cone_texture = loadResult.gltexturenum;
        }
        else
        {
            gEngfuncs.Con_Printf("R_NewMapLight: Failed to load %s.\n", r_flashlight_cone_texture_name.c_str());
        }
    }
    else
    {
        r_flashlight_cone_texture = 0;
    }
}

void R_ResetAdaptiveFlashlight()
{
    s_AdaptiveFlashlightTracker = {};
}

void R_AdaptiveFlashlightImpulse()
{
    s_AdaptiveFlashlightTracker.OnImpulse(*cl_time);
}

void R_AdaptiveFlashlightHudState(bool on)
{
    s_AdaptiveFlashlightTracker.OnHudState(*cl_time, on);
}

static bool R_FlashlightSpotlightsEnabled()
{
    return r_flashlight_enable && r_flashlight_enable->GetValue() >= 1 && R_IsDeferredRenderingEnabled();
}

/*
	Purpose: determine if dl is an engine flashlight.
*/
static cl_entity_t* R_GetEngineFlashlightPlayer(dlight_t* dl)
{
    if (!R_FlashlightSpotlightsEnabled())
        return nullptr;

    if (dl->key >= 1 && dl->key <= gEngfuncs.GetMaxClients())
    {
        auto ent = gEngfuncs.GetEntityByIndex(dl->key);

        if (ent && ent->player)
            return ent;
    }

    if (g_bIsAoMDC)
    {
        if (dl->key == 0 && dl->decay == 100 && dl->radius == 110 && dl->minlight == 0 && dl->color.r == 48 && dl->color.g == 48 && dl->color.b == 48)
        {
            dl->key = gEngfuncs.GetLocalPlayer()->index;
        }
    }

    return nullptr;
}

void R_SetGBufferBlend(int blendsrc, int blenddst)
{
    if (!R_IsRenderingGBuffer())
        return;

    for (int i = 0; i < gbuffer_attachment_count; ++i)
    {
        if (gbuffer_attachments[i] == GL_COLOR_ATTACHMENT0 + GBUFFER_INDEX_DIFFUSE)
            glBlendFunci(i, blendsrc, blenddst);

        if (gbuffer_attachments[i] == GL_COLOR_ATTACHMENT0 + GBUFFER_INDEX_LIGHTMAP)
            glBlendFunci(i, blendsrc, blenddst);

        if (gbuffer_attachments[i] == GL_COLOR_ATTACHMENT0 + GBUFFER_INDEX_WORLDNORM)
            glBlendFunci(i, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        if (gbuffer_attachments[i] == GL_COLOR_ATTACHMENT0 + GBUFFER_INDEX_SPECULAR)
            glBlendFunci(i, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
}

void R_SetGBufferMask(int mask)
{
    if (!R_IsRenderingGBuffer())
        return;

    if (gbuffer_mask == mask)
        return;

    gbuffer_mask = mask;

    gbuffer_attachment_count = 0;

    for (int i = 0; i < GBUFFER_INDEX_MAX; ++i)
    {
        if (mask & (1 << i))
        {
            gbuffer_attachments[gbuffer_attachment_count] = GL_COLOR_ATTACHMENT0 + i;
            gbuffer_attachment_count++;
        }
    }

    glDrawBuffers(gbuffer_attachment_count, gbuffer_attachments);
}

bool R_IsDeferredRenderingEnabled(void)
{
    if ((int)r_deferred_lighting->value < 1)
        return false;

    if ((int)r_gamma_blend->value >= 1)
        return false;

    if ((*r_refdef.onlyClientDraws))
        return false;

    if (CL_IsDevOverviewMode())
        return false;

    return true;
}

/*

	Purpose : Switch to s_GBufferFBO
*/

bool R_CanRenderGBuffer(void)
{
    if (!R_IsDeferredRenderingEnabled())
        return false;

    if (R_IsRenderingWaterView())
        return false;

    if (R_IsRenderingShadowView())
        return false;

    if (R_IsRenderingPortal())
        return false;

    return true;
}

void R_BeginRenderGBuffer(void)
{
    if (!R_CanRenderGBuffer())
        return;

    GL_BeginDebugGroup("R_BeginRenderGBuffer");

    r_draw_gbuffer = true;
    gbuffer_mask   = -1;

    GL_BindFrameBuffer(&s_GBufferFBO);

    R_SetGBufferMask(GBUFFER_MASK_ALL);

    R_SetGBufferBlend(GL_ONE, GL_ZERO);

    vec4_t vecClearColor = {0, 0, 0, 0};

    GL_ClearColorDepthStencil(vecClearColor, 1, STENCIL_MASK_NONE, STENCIL_MASK_ALL);

    GL_EndDebugGroup();
}

bool Util_IsOriginInCone(const float* origin, const float* cone_origin, const float* cone_vforward, float cone_cosine, float cone_distance)
{
    float dir[3];
    VectorSubtract(origin, cone_origin, dir);

    float dist = VectorLength(dir);

    if (dist > cone_distance)
        return false;

    VectorNormalize(dir);

    auto dot = DotProduct(cone_vforward, dir);

    return dot > cone_cosine;
}

void R_AddVisibleDynamicLight(const std::shared_ptr<CDynamicLight>& dynamicLight)
{
    if (dynamicLight->type == DynamicLightType_Point)
    {
        float radius = dynamicLight->size;

        if (VectorDistance((*r_refdef.vieworg), dynamicLight->origin) > radius + 32)
        {
            //outside sphere ? do AABB check
            vec3_t mins, maxs;
            for (int j = 0; j < 3; j++)
            {
                mins[j] = dynamicLight->origin[j] - radius;
                maxs[j] = dynamicLight->origin[j] + radius;
            }

            if (R_CullBox(mins, maxs))
                return;

            if (!triapi_BoxInPVS(mins, maxs))
                return;

            g_VisibleDynamicLights.emplace_back(dynamicLight, true);
        }
        else
        {
            g_VisibleDynamicLights.emplace_back(dynamicLight, false);
        }
    }
    else if (dynamicLight->type == DynamicLightType_Spot)
    {
        float maxRadius = max(dynamicLight->size, dynamicLight->distance);

        //outside sphere ? do AABB check
        vec3_t mins, maxs;
        for (int j = 0; j < 3; j++)
        {
            mins[j] = dynamicLight->origin[j] - maxRadius;
            maxs[j] = dynamicLight->origin[j] + maxRadius;
        }

        if (R_CullBox(mins, maxs))
            return;

        if (!triapi_BoxInPVS(mins, maxs))
            return;

        vec3_t dlight_vforward;
        vec3_t dlight_vright;
        vec3_t dlight_vup;
        AngleVectors(dynamicLight->angles, dlight_vforward, dlight_vright, dlight_vup);

        vec3_t adjustedOrigin;
        VectorMA(dynamicLight->origin, -24.0f, dlight_vforward, adjustedOrigin);
        float adjustedDistance = dynamicLight->distance + 64.0f;

        float coneAngle    = dynamicLight->coneAngle;
        float coneCosAngle = cosf(coneAngle);

        if (!Util_IsOriginInCone((*r_refdef.vieworg), adjustedOrigin, dlight_vforward, coneCosAngle, adjustedDistance))
        {
            g_VisibleDynamicLights.emplace_back(dynamicLight, true);
        }
        else
        {
            g_VisibleDynamicLights.emplace_back(dynamicLight, false);
        }
    }
    else if (dynamicLight->type == DynamicLightType_Directional)
    {
        //No vis check, always visible
        g_VisibleDynamicLights.emplace_back(dynamicLight, false);
    }
}

void R_ClearAutomaticMapLights()
{
    s_AutomaticSun.reset();
    s_AutomaticLocalLights.clear();
}

void R_LoadAutomaticMapLights(const std::vector<bspentity_t*>& entities, size_t bspEntityCount)
{
    R_ClearAutomaticMapLights();
    if (!s_AutomaticMapShadows || s_AutomaticMapShadows->value <= 0 || !g_BSPDynamicLights.empty() || bspEntityCount == 0)
        return;

    const auto world = *cl_worldmodel;
    if (!world || !world->nodes)
        return;

    const auto key = [](bspentity_t* entity, const char* name) -> std::string_view {
        const char* value = ValueForKey(entity, name);
        return value ? std::string_view(value) : std::string_view{};
    };

    // Match target positions from the BSP itself, using RAD's first matching name.
    std::unordered_map<std::string_view, bspentity_t*> targets;
    for (size_t i = 0; i < bspEntityCount; ++i)
    {
        auto       entity = entities[i];
        const auto name   = key(entity, "targetname");
        if (!name.empty())
            targets.try_emplace(name, entity);
    }

    const auto projection = BspLightImport::FitSunProjection(
        {world->mins[0], world->mins[1], world->mins[2]},
        {world->maxs[0], world->maxs[1], world->maxs[2]});
    float sunPower = 0;

    for (size_t i = 0; i < bspEntityCount; ++i)
    {
        auto       entity    = entities[i];
        const auto classname = key(entity, "classname");
        if (classname != "light" && classname != "light_spot" && classname != "light_environment")
            continue;

        const BspLightImport::Entity keys{
            classname, key(entity, "origin"), key(entity, "_light"), key(entity, "target"),
            key(entity, "targetname"), key(entity, "style"), key(entity, "spawnflags"),
            key(entity, "angles"), key(entity, "angle"), key(entity, "pitch"),
            key(entity, "_cone"), key(entity, "_cone2"), key(entity, "_fade")};
        const auto target   = targets.find(keys.target);
        const auto imported = BspLightImport::Convert(keys, target == targets.end() ? std::nullopt : BspLightImport::ReadVector(key(target->second, "origin")));
        if (!imported)
            continue;

        const bool directional = imported->type == BspLightImport::Type::Directional;
        if (directional && (!projection || imported->power <= sunPower))
            continue;

        auto light = std::make_shared<CDynamicLight>();
        VectorCopy(imported->color, light->color);
        VectorCopy(imported->angles, light->angles);
        light->diffuse = imported->diffuse;
        light->shadow  = 1;

        if (directional)
        {
            VectorCopy(projection->center, light->origin);
            light->type                     = DynamicLightType_Directional;
            light->size                     = projection->width;
            light->static_shadow_half_depth = projection->halfDepth;
            light->static_shadow_size       = 2048;
            light->dynamic_shadow_size      = 1024;
            light->bBakedSun                = true;
            light->diffuse                  = (std::min)(imported->power / 400.0f, 0.65f);
            sunPower                        = imported->power;
            s_AutomaticSun                  = std::move(light);
            continue;
        }

        VectorCopy(imported->origin, light->origin);
        if (Mod_PointInLeaf(light->origin, world)->contents == CONTENTS_SOLID)
            continue;

        light->size                = imported->range;
        light->dynamic_shadow_size = 256;
        if (imported->type == BspLightImport::Type::Spot)
        {
            light->type      = DynamicLightType_Spot;
            light->distance  = imported->range;
            light->coneAngle = imported->coneAngle;
            light->size      = imported->range * std::tan(imported->coneAngle);
        }
        else
        {
            light->type = DynamicLightType_Point;
        }
        s_AutomaticLocalLights.emplace_back(std::move(light));
    }

    gEngfuncs.Con_Printf("Renderer automatic map shadows: %d sun, %u local lights\n",
                         s_AutomaticSun ? 1 : 0, static_cast<unsigned>(s_AutomaticLocalLights.size()));
}

bool R_AutomaticMapLightsEnabled()
{
    return (s_AutomaticSun || !s_AutomaticLocalLights.empty()) &&
        s_AutomaticMapShadows->value > 0 && R_ShouldRenderShadow();
}

void R_AddVisibleAutomaticMapLights()
{
    if (!R_AutomaticMapLightsEnabled() || !R_CanRenderGBuffer())
        return;

    if (s_AutomaticSun)
        R_AddVisibleDynamicLight(s_AutomaticSun);

    const auto start = g_VisibleDynamicLights.size();
    for (const auto& light : s_AutomaticLocalLights)
        R_AddVisibleDynamicLight(light);

    constexpr size_t maxVisibleLocalLights = 4;
    auto             first                 = g_VisibleDynamicLights.begin() + start;
    if (g_VisibleDynamicLights.size() - start > maxVisibleLocalLights)
    {
        const auto score = [](const CVisibleDynamicLightEntry& entry) {
            const auto&  light            = *entry.m_pDynamicLight;
            const float  range            = light.type == DynamicLightType_Spot ? light.distance : light.size;
            const double relativeDistance = VectorDistance((*r_refdef.vieworg), light.origin) / range;
            return light.diffuse / (1.0 + relativeDistance * relativeDistance);
        };
        const auto limit = first + maxVisibleLocalLights;
        std::partial_sort(first, limit, g_VisibleDynamicLights.end(), [&](const auto& a, const auto& b) {
            return score(a) > score(b);
        });
        g_VisibleDynamicLights.erase(limit, g_VisibleDynamicLights.end());
    }

    // A player walking through the map must not accumulate one set of GPU
    // shadow textures for every light they have ever passed.
    for (const auto& light : s_AutomaticLocalLights)
    {
        if (light->pDynamicShadowTexture && std::none_of(first, g_VisibleDynamicLights.end(), [&](const auto& entry) {
                return entry.m_pDynamicLight == light;
            }))
        {
            light->pDynamicShadowTexture.reset();
            light->pShadowCasterCache.reset();
            light->shadowCache.Invalidate();
            light->shadowProjectionValid = false;
        }
    }
}

/*
	Purpose: iterate through all visible dynamic lights
*/
void R_IterateVisibleDynamicLights(
    fnPointLightCallback       pointlightCallback,
    fnSpotLightCallback        spotlightCallback,
    fnDirectionalLightCallback directionalLightCallback,
    void*                      context)
{
    for (size_t i = 0; i < g_VisibleDynamicLights.size(); i++)
    {
        const auto& entry = g_VisibleDynamicLights[i];

        const auto& dynamicLight = entry.m_pDynamicLight;

        if (dynamicLight->type == DynamicLightType_Point)
        {
            PointLightCallbackArgs args{};
            args.light = dynamicLight.get();

            args.radius = dynamicLight->size;
            VectorCopy(dynamicLight->origin, args.origin);

            VectorCopy(dynamicLight->color, args.color);
            args.ambient     = dynamicLight->ambient;
            args.diffuse     = dynamicLight->diffuse;
            args.specular    = dynamicLight->specular;
            args.specularpow = dynamicLight->specularpow;

            if (dynamicLight->shadow > 0)
            {
                args.ppDynamicShadowTexture = &dynamicLight->pDynamicShadowTexture;
                args.ppStaticShadowTexture  = &dynamicLight->pStaticShadowTexture;
                args.staticShadowSize       = dynamicLight->static_shadow_size;
                args.dynamicShadowSize      = dynamicLight->dynamic_shadow_size;
            }

            args.bVolume           = entry.m_bVolume;
            args.sourceEntityIndex = dynamicLight->source_entity_index;

            pointlightCallback(&args, context);
        }
        else if (dynamicLight->type == DynamicLightType_Spot)
        {
            SpotLightCallbackArgs args{};
            args.light = dynamicLight.get();

            args.radius    = dynamicLight->size;
            args.distance  = dynamicLight->distance;
            args.coneAngle = dynamicLight->coneAngle;
            VectorCopy(dynamicLight->origin, args.origin);
            VectorCopy(dynamicLight->angles, args.angles);

            VectorCopy(dynamicLight->color, args.color);
            args.ambient     = dynamicLight->ambient;
            args.diffuse     = dynamicLight->diffuse;
            args.specular    = dynamicLight->specular;
            args.specularpow = dynamicLight->specularpow;

            if (dynamicLight->shadow > 0)
            {
                args.ppDynamicShadowTexture = &dynamicLight->pDynamicShadowTexture;
                args.ppStaticShadowTexture  = &dynamicLight->pStaticShadowTexture;
                args.staticShadowSize       = dynamicLight->static_shadow_size;
                args.dynamicShadowSize      = dynamicLight->dynamic_shadow_size;
            }

            args.bVolume           = entry.m_bVolume;
            args.sourceEntityIndex = dynamicLight->source_entity_index;

            spotlightCallback(&args, context);
        }
        else if (dynamicLight->type == DynamicLightType_Directional)
        {
            DirectionalLightCallbackArgs args{};
            VectorCopy(dynamicLight->origin, args.origin);
            VectorCopy(dynamicLight->angles, args.angles);
            args.size = dynamicLight->size;

            VectorCopy(dynamicLight->color, args.color);
            args.ambient     = dynamicLight->ambient;
            args.diffuse     = dynamicLight->diffuse;
            args.specular    = dynamicLight->specular;
            args.specularpow = dynamicLight->specularpow;

            if (dynamicLight->shadow > 0)
            {
                args.ppStaticShadowTexture  = &dynamicLight->pStaticShadowTexture;
                args.ppDynamicShadowTexture = &dynamicLight->pDynamicShadowTexture;
                args.dynamicShadowSize      = dynamicLight->dynamic_shadow_size;
                args.staticShadowSize       = dynamicLight->static_shadow_size;
                args.csmLambda              = dynamicLight->csm_lambda;
                args.staticShadowHalfDepth  = dynamicLight->static_shadow_half_depth;
                args.csmMargin              = dynamicLight->csm_margin;
            }

            args.bBakedSun         = dynamicLight->bBakedSun;
            args.bVolume           = entry.m_bVolume;
            args.sourceEntityIndex = dynamicLight->source_entity_index;

            directionalLightCallback(&args, context);
        }
    }
}

void R_LightShadingPass(void)
{
    const CubemapShadow::SamplingScope shadowSampling;
    GL_BeginDebugGroup("R_LightShadingPass");

    //Write to GBuffer->lightmap only whatsoever
    GL_BindFrameBuffer(&s_GBufferFBO);
    glDrawBuffer(GL_COLOR_ATTACHMENT0 + GBUFFER_INDEX_LIGHTMAP);

    //Disable depth write and re-enable later after light pass.
    glDepthMask(GL_FALSE);

    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);

    //Texture unit 0 = GBuffer diffuse
    GL_BindTextureUnit(DSHADE_BIND_DIFFUSE_TEXTURE, GL_TEXTURE_2D, s_GBufferFBO.s_hBackBufferTex);

    //Texture unit 1 = GBuffer lightmap
    GL_BindTextureUnit(DSHADE_BIND_LIGHTMAP_TEXTURE, GL_TEXTURE_2D, s_GBufferFBO.s_hBackBufferTex2);

    //Texture unit 2 = GBuffer worldnorm
    GL_BindTextureUnit(DSHADE_BIND_WORLDNORM_TEXTURE, GL_TEXTURE_2D, s_GBufferFBO.s_hBackBufferTex3);

    //Texture unit 3 = GBuffer specular
    GL_BindTextureUnit(DSHADE_BIND_SPECULAR_TEXTURE, GL_TEXTURE_2D, s_GBufferFBO.s_hBackBufferTex4);

    //Texture unit 4 = Depth texture
    GL_BindTextureUnit(DSHADE_BIND_DEPTH_TEXTURE, GL_TEXTURE_2D, GL_GetFrameBufferDepthTexture(&s_GBufferFBO));

    //Texture unit 5 = Stencil texture
    if (s_GBufferFBO.s_hBackBufferStencilView)
    {
        GL_BindTextureUnit(DSHADE_BIND_STENCIL_TEXTURE, GL_TEXTURE_2D, s_GBufferFBO.s_hBackBufferStencilView);
    }

    //Texture unit 6 = Flashlight cone texture
    if (r_flashlight_cone_texture)
    {
        GL_BindTextureUnit(DSHADE_BIND_CONE_TEXTURE, GL_TEXTURE_2D, r_flashlight_cone_texture);
    }

    const auto PointLightCallback = [](PointLightCallbackArgs* args, void* context) {
        if (args->bVolume)
        {
            GL_BeginDebugGroup("R_LightShadingPass - DrawVolumePointLight");

            GL_BindVAO(r_sphere_vao);

            vec3_t angles = {0, 0, 0};
            vec3_t origin = {args->origin[0], args->origin[1], args->origin[2]};
            vec3_t scales = {args->radius, args->radius, args->radius};

            float modelmatrix[4][4];
            Matrix4x4_CreateFromEntityEx(modelmatrix, angles, origin, scales);

            float modelmatrix_T[4][4];
            Matrix4x4_Transpose(modelmatrix_T, modelmatrix);

            program_state_t DLightProgramState = DLIGHT_POINT_ENABLED | DLIGHT_VOLUME_ENABLED;

            std::shared_ptr<IShadowTexture> pStaticShadowTexture;
            std::shared_ptr<IShadowTexture> pDynamicShadowTexture;

            if (args->ppStaticShadowTexture)
                pStaticShadowTexture = (*args->ppStaticShadowTexture);

            if (pStaticShadowTexture && pStaticShadowTexture->IsReady() && pStaticShadowTexture->IsCubemap())
            {
                DLightProgramState |= DLIGHT_STATIC_CUBEMAP_SHADOW_TEXTURE_ENABLED;
                DLightProgramState |= DLIGHT_PCF_ENABLED;
            }

            if (args->ppDynamicShadowTexture)
                pDynamicShadowTexture = (*args->ppDynamicShadowTexture);

            if (pDynamicShadowTexture && pDynamicShadowTexture->IsReady() && pDynamicShadowTexture->IsCubemap())
            {
                DLightProgramState |= DLIGHT_DYNAMIC_CUBEMAP_SHADOW_TEXTURE_ENABLED;
                DLightProgramState |= DLIGHT_PCF_ENABLED;
            }

            dlight_program_t prog = {0};
            R_UseDLightProgram(DLightProgramState, &prog);

            if (prog.u_modelmatrix != -1)
            {
                glUniformMatrix4fv(prog.u_modelmatrix, 1, false, (float*)modelmatrix_T);
            }
            if (prog.u_lightpos != -1)
            {
                glUniform3f(prog.u_lightpos, args->origin[0], args->origin[1], args->origin[2]);
            }
            if (prog.u_lightcolor != -1)
            {
                glUniform3f(prog.u_lightcolor, args->color[0], args->color[1], args->color[2]);
            }
            if (prog.u_lightradius != -1)
            {
                glUniform1f(prog.u_lightradius, args->radius);
            }
            if (prog.u_lightambient != -1)
            {
                glUniform1f(prog.u_lightambient, args->ambient);
            }
            if (prog.u_lightdiffuse != -1)
            {
                glUniform1f(prog.u_lightdiffuse, args->diffuse);
            }
            if (prog.u_lightspecular != -1)
            {
                glUniform1f(prog.u_lightspecular, args->specular);
            }
            if (prog.u_lightspecularpow != -1)
            {
                glUniform1f(prog.u_lightspecularpow, args->specularpow);
            }

            if ((DLightProgramState & DLIGHT_STATIC_CUBEMAP_SHADOW_TEXTURE_ENABLED) && pStaticShadowTexture)
            {
                if (prog.u_staticCubemapShadowTexel != -1)
                {
                    glUniform2f(prog.u_staticCubemapShadowTexel, (float)pStaticShadowTexture->GetTextureSize(), 1.0f / (float)pStaticShadowTexture->GetTextureSize());
                }

                GL_BindTextureUnit(DSHADE_BIND_STATIC_CUBEMAP_SHADOW_TEXTURE, GL_TEXTURE_CUBE_MAP, pStaticShadowTexture->GetDepthTexture());
            }

            if ((DLightProgramState & DLIGHT_DYNAMIC_CUBEMAP_SHADOW_TEXTURE_ENABLED) && pDynamicShadowTexture)
            {
                if (prog.u_dynamicCubemapShadowTexel != -1)
                {
                    glUniform2f(prog.u_dynamicCubemapShadowTexel, (float)pDynamicShadowTexture->GetTextureSize(), 1.0f / (float)pDynamicShadowTexture->GetTextureSize());
                }

                GL_BindTextureUnit(DSHADE_BIND_DYNAMIC_CUBEMAP_SHADOW_TEXTURE, GL_TEXTURE_CUBE_MAP, pDynamicShadowTexture->GetDepthTexture());
            }

            glDrawElements(GL_TRIANGLES, X_SEGMENTS * Y_SEGMENTS * 6, GL_UNSIGNED_INT, 0);

            if ((DLightProgramState & DLIGHT_DYNAMIC_CUBEMAP_SHADOW_TEXTURE_ENABLED) && pDynamicShadowTexture)
            {
                GL_BindTextureUnit(DSHADE_BIND_DYNAMIC_CUBEMAP_SHADOW_TEXTURE, GL_TEXTURE_CUBE_MAP, 0);
            }

            if ((DLightProgramState & DLIGHT_STATIC_CUBEMAP_SHADOW_TEXTURE_ENABLED) && pStaticShadowTexture)
            {
                GL_BindTextureUnit(DSHADE_BIND_STATIC_CUBEMAP_SHADOW_TEXTURE, GL_TEXTURE_CUBE_MAP, 0);
            }

            GL_UseProgram(0);

            GL_BindVAO(0);

            GL_EndDebugGroup();
        }
        else
        {
            GL_BeginDebugGroup("R_LightShadingPass - DrawFullscreenPointLight");

            GL_Set2D();

            GL_BindVAO(r_empty_vao);

            program_state_t DLightProgramState = DLIGHT_POINT_ENABLED;

            std::shared_ptr<IShadowTexture> pStaticShadowTexture;
            std::shared_ptr<IShadowTexture> pDynamicShadowTexture;

            if (args->ppStaticShadowTexture)
                pStaticShadowTexture = (*args->ppStaticShadowTexture);

            if (pStaticShadowTexture && pStaticShadowTexture->IsReady() && pStaticShadowTexture->IsCubemap())
            {
                DLightProgramState |= DLIGHT_STATIC_CUBEMAP_SHADOW_TEXTURE_ENABLED;
                DLightProgramState |= DLIGHT_PCF_ENABLED;
            }

            if (args->ppDynamicShadowTexture)
                pDynamicShadowTexture = (*args->ppDynamicShadowTexture);

            if (pDynamicShadowTexture && pDynamicShadowTexture->IsReady() && pDynamicShadowTexture->IsCubemap())
            {
                DLightProgramState |= DLIGHT_DYNAMIC_CUBEMAP_SHADOW_TEXTURE_ENABLED;
                DLightProgramState |= DLIGHT_PCF_ENABLED;
            }

            dlight_program_t prog = {0};
            R_UseDLightProgram(DLightProgramState, &prog);
            if (prog.u_lightpos != -1)
            {
                glUniform3f(prog.u_lightpos, args->origin[0], args->origin[1], args->origin[2]);
            }
            if (prog.u_lightcolor != -1)
            {
                glUniform3f(prog.u_lightcolor, args->color[0], args->color[1], args->color[2]);
            }
            if (prog.u_lightradius != -1)
            {
                glUniform1f(prog.u_lightradius, args->radius);
            }
            if (prog.u_lightambient != -1)
            {
                glUniform1f(prog.u_lightambient, args->ambient);
            }
            if (prog.u_lightdiffuse != -1)
            {
                glUniform1f(prog.u_lightdiffuse, args->diffuse);
            }
            if (prog.u_lightspecular != -1)
            {
                glUniform1f(prog.u_lightspecular, args->specular);
            }
            if (prog.u_lightspecularpow != -1)
            {
                glUniform1f(prog.u_lightspecularpow, args->specularpow);
            }

            if ((DLightProgramState & DLIGHT_STATIC_CUBEMAP_SHADOW_TEXTURE_ENABLED) && pStaticShadowTexture)
            {
                if (prog.u_staticCubemapShadowTexel != -1)
                {
                    glUniform2f(prog.u_staticCubemapShadowTexel, (float)pStaticShadowTexture->GetTextureSize(), 1.0f / (float)pStaticShadowTexture->GetTextureSize());
                }

                GL_BindTextureUnit(DSHADE_BIND_STATIC_CUBEMAP_SHADOW_TEXTURE, GL_TEXTURE_CUBE_MAP, pStaticShadowTexture->GetDepthTexture());
            }

            if ((DLightProgramState & DLIGHT_DYNAMIC_CUBEMAP_SHADOW_TEXTURE_ENABLED) && pDynamicShadowTexture)
            {
                if (prog.u_dynamicCubemapShadowTexel != -1)
                {
                    glUniform2f(prog.u_dynamicCubemapShadowTexel, (float)pDynamicShadowTexture->GetTextureSize(), 1.0f / (float)pDynamicShadowTexture->GetTextureSize());
                }

                GL_BindTextureUnit(DSHADE_BIND_DYNAMIC_CUBEMAP_SHADOW_TEXTURE, GL_TEXTURE_CUBE_MAP, pDynamicShadowTexture->GetDepthTexture());
            }

            const uint32_t indices[] = {0, 1, 2, 2, 3, 0};
            glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, indices);

            if ((DLightProgramState & DLIGHT_DYNAMIC_CUBEMAP_SHADOW_TEXTURE_ENABLED) && pDynamicShadowTexture)
            {
                GL_BindTextureUnit(DSHADE_BIND_DYNAMIC_CUBEMAP_SHADOW_TEXTURE, GL_TEXTURE_CUBE_MAP, 0);
            }

            if ((DLightProgramState & DLIGHT_STATIC_CUBEMAP_SHADOW_TEXTURE_ENABLED) && pStaticShadowTexture)
            {
                GL_BindTextureUnit(DSHADE_BIND_STATIC_CUBEMAP_SHADOW_TEXTURE, GL_TEXTURE_CUBE_MAP, 0);
            }

            GL_UseProgram(0);

            GL_BindVAO(0);

            GL_Finish2D();

            GL_EndDebugGroup();
        }
    };

    const auto SpotLightCallback = [](SpotLightCallbackArgs* args, void* context) {
        vec3_t angles = {args->angles[0], args->angles[1], args->angles[2]};
        vec3_t origin = {args->origin[0], args->origin[1], args->origin[2]};
        vec3_t scales = {args->distance, args->radius, args->radius};

        vec3_t v_forward{}, v_right{}, v_up{};
        AngleVectors(angles, v_forward, v_right, v_up);

        if (args->bVolume)
        {
            GL_BeginDebugGroup("R_LightShadingPass - DrawConeSpotLight");

            GL_BindVAO(r_cone_vao);

            float modelmatrix[4][4];
            Matrix4x4_CreateFromEntityEx(modelmatrix, angles, origin, scales);

            float modelmatrix_T[4][4];
            Matrix4x4_Transpose(modelmatrix_T, modelmatrix);

            program_state_t DLightProgramState = DLIGHT_SPOT_ENABLED | DLIGHT_VOLUME_ENABLED;

            if (r_flashlight_cone_texture)
            {
                DLightProgramState |= DLIGHT_CONE_TEXTURE_ENABLED;
            }

            std::shared_ptr<IShadowTexture> pStaticShadowTexture;
            std::shared_ptr<IShadowTexture> pDynamicShadowTexture;

            if (args->ppDynamicShadowTexture)
                pDynamicShadowTexture = (*args->ppDynamicShadowTexture);

            if (pDynamicShadowTexture && pDynamicShadowTexture->IsReady())
            {
                DLightProgramState |= DLIGHT_DYNAMIC_SHADOW_TEXTURE_ENABLED;
            }

            dlight_program_t prog = {0};
            R_UseDLightProgram(DLightProgramState, &prog);

            if (prog.u_modelmatrix != -1)
            {
                glUniformMatrix4fv(prog.u_modelmatrix, 1, false, (float*)modelmatrix_T);
            }
            if (prog.u_lightdir != -1)
            {
                glUniform3f(prog.u_lightdir, v_forward[0], v_forward[1], v_forward[2]);
            }
            if (prog.u_lightright != -1)
            {
                glUniform3f(prog.u_lightright, v_right[0], v_right[1], v_right[2]);
            }
            if (prog.u_lightup != -1)
            {
                glUniform3f(prog.u_lightup, v_up[0], v_up[1], v_up[2]);
            }
            if (prog.u_lightpos != -1)
            {
                glUniform3f(prog.u_lightpos, args->origin[0], args->origin[1], args->origin[2]);
            }
            if (prog.u_lightcolor != -1)
            {
                glUniform3f(prog.u_lightcolor, args->color[0], args->color[1], args->color[2]);
            }
            if (prog.u_lightcone != -1)
            {
                float coneCosAngle = cosf(args->coneAngle);
                float coneSinAngle = sinf(args->coneAngle);
                glUniform2f(prog.u_lightcone, coneCosAngle, coneSinAngle);
            }
            if (prog.u_lightradius != -1)
            {
                glUniform1f(prog.u_lightradius, args->distance);
            }
            if (prog.u_lightambient != -1)
            {
                glUniform1f(prog.u_lightambient, args->ambient);
            }
            if (prog.u_lightdiffuse != -1)
            {
                glUniform1f(prog.u_lightdiffuse, args->diffuse);
            }
            if (prog.u_lightspecular != -1)
            {
                glUniform1f(prog.u_lightspecular, args->specular);
            }
            if (prog.u_lightspecularpow != -1)
            {
                glUniform1f(prog.u_lightspecularpow, args->specularpow);
            }

            if ((DLightProgramState & DLIGHT_DYNAMIC_SHADOW_TEXTURE_ENABLED) && pDynamicShadowTexture)
            {
                if (prog.u_dynamicShadowTexel != -1)
                {
                    glUniform2f(prog.u_dynamicShadowTexel, pDynamicShadowTexture->GetTextureSize(), 1.0f / (float)pDynamicShadowTexture->GetTextureSize());
                }

                if (prog.u_dynamicShadowMatrix != -1)
                {
                    glUniformMatrix4fv(prog.u_dynamicShadowMatrix, 1, false, (float*)pDynamicShadowTexture->GetShadowMatrix(0));
                }

                GL_BindTextureUnit(DSHADE_BIND_DYNAMIC_SHADOW_TEXTURE, GL_TEXTURE_2D, pDynamicShadowTexture->GetDepthTexture());
            }

            glDrawArrays(GL_TRIANGLES, 0, X_SEGMENTS * 6);

            if ((DLightProgramState & DLIGHT_DYNAMIC_SHADOW_TEXTURE_ENABLED) && pDynamicShadowTexture)
            {
                GL_BindTextureUnit(DSHADE_BIND_DYNAMIC_SHADOW_TEXTURE, GL_TEXTURE_2D, 0);
            }

            GL_UseProgram(0);

            GL_BindVAO(0);

            GL_EndDebugGroup();
        }
        else
        {
            GL_BeginDebugGroup("R_LightShadingPass - DrawFullscreenSpotLight");

            GL_Set2D();

            GL_BindVAO(r_empty_vao);

            program_state_t DLightProgramState = DLIGHT_SPOT_ENABLED;

            if (r_flashlight_cone_texture)
            {
                DLightProgramState |= DLIGHT_CONE_TEXTURE_ENABLED;
            }

            std::shared_ptr<IShadowTexture> pStaticShadowTexture;
            std::shared_ptr<IShadowTexture> pDynamicShadowTexture;

            if (args->ppDynamicShadowTexture)
                pDynamicShadowTexture = (*args->ppDynamicShadowTexture);

            if (pDynamicShadowTexture && pDynamicShadowTexture->IsReady())
            {
                DLightProgramState |= DLIGHT_DYNAMIC_SHADOW_TEXTURE_ENABLED;
            }

            dlight_program_t prog = {0};
            R_UseDLightProgram(DLightProgramState, &prog);

            if (prog.u_lightdir != -1)
            {
                glUniform3f(prog.u_lightdir, v_forward[0], v_forward[1], v_forward[2]);
            }
            if (prog.u_lightright != -1)
            {
                glUniform3f(prog.u_lightright, v_right[0], v_right[1], v_right[2]);
            }
            if (prog.u_lightup != -1)
            {
                glUniform3f(prog.u_lightup, v_up[0], v_up[1], v_up[2]);
            }
            if (prog.u_lightpos != -1)
            {
                glUniform3f(prog.u_lightpos, args->origin[0], args->origin[1], args->origin[2]);
            }
            if (prog.u_lightcolor != -1)
            {
                glUniform3f(prog.u_lightcolor, args->color[0], args->color[1], args->color[2]);
            }
            if (prog.u_lightcone != -1)
            {
                float coneCosAngle = cosf(args->coneAngle);
                float coneSinAngle = sinf(args->coneAngle);
                glUniform2f(prog.u_lightcone, coneCosAngle, coneSinAngle);
            }
            if (prog.u_lightradius != -1)
            {
                glUniform1f(prog.u_lightradius, args->distance);
            }
            if (prog.u_lightambient != -1)
            {
                glUniform1f(prog.u_lightambient, args->ambient);
            }
            if (prog.u_lightdiffuse != -1)
            {
                glUniform1f(prog.u_lightdiffuse, args->diffuse);
            }
            if (prog.u_lightspecular != -1)
            {
                glUniform1f(prog.u_lightspecular, args->specular);
            }
            if (prog.u_lightspecularpow != -1)
            {
                glUniform1f(prog.u_lightspecularpow, args->specularpow);
            }

            if ((DLightProgramState & DLIGHT_DYNAMIC_SHADOW_TEXTURE_ENABLED) && pDynamicShadowTexture)
            {
                if (prog.u_dynamicShadowTexel != -1)
                {
                    glUniform2f(prog.u_dynamicShadowTexel, pDynamicShadowTexture->GetTextureSize(), 1.0f / (float)pDynamicShadowTexture->GetTextureSize());
                }

                if (prog.u_dynamicShadowMatrix != -1)
                {
                    glUniformMatrix4fv(prog.u_dynamicShadowMatrix, 1, false, (float*)pDynamicShadowTexture->GetShadowMatrix(0));
                }

                GL_BindTextureUnit(DSHADE_BIND_DYNAMIC_SHADOW_TEXTURE, GL_TEXTURE_2D, pDynamicShadowTexture->GetDepthTexture());
            }

            const uint32_t indices[] = {0, 1, 2, 2, 3, 0};
            glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, indices);

            if ((DLightProgramState & DLIGHT_DYNAMIC_SHADOW_TEXTURE_ENABLED) && pDynamicShadowTexture)
            {
                GL_BindTextureUnit(DSHADE_BIND_DYNAMIC_SHADOW_TEXTURE, GL_TEXTURE_2D, 0);
            }

            GL_BindVAO(0);

            GL_Finish2D();

            GL_EndDebugGroup();
        }
    };

    const auto DirectionalLightCallback = [](DirectionalLightCallbackArgs* args, void* context) {
        program_state_t DLightProgramState = DLIGHT_DIRECTIONAL_ENABLED;

        std::shared_ptr<IShadowTexture> pStaticShadowTexture;
        std::shared_ptr<IShadowTexture> pDynamicShadowTexture;

        if (args->ppStaticShadowTexture)
            pStaticShadowTexture = (*args->ppStaticShadowTexture);

        if (pStaticShadowTexture && pStaticShadowTexture->IsSingleLayer() && pStaticShadowTexture->IsReady())
        {
            DLightProgramState |= DLIGHT_STATIC_SHADOW_TEXTURE_ENABLED;
        }

        if (args->ppDynamicShadowTexture)
            pDynamicShadowTexture = (*args->ppDynamicShadowTexture);

        if (pDynamicShadowTexture && pDynamicShadowTexture->IsCascaded() && pDynamicShadowTexture->IsReady())
        {
            DLightProgramState |= DLIGHT_CSM_SHADOW_TEXTURE_ENABLED;
        }

        if (args->bBakedSun)
        {
            constexpr program_state_t sunShadowTextures = DLIGHT_STATIC_SHADOW_TEXTURE_ENABLED | DLIGHT_CSM_SHADOW_TEXTURE_ENABLED;
            if ((DLightProgramState & sunShadowTextures) != sunShadowTextures)
                return;

            DLightProgramState |= DLIGHT_BAKED_SUN_SHADOW_ENABLED;
        }

        GL_BeginDebugGroup("R_LightShadingPass - DrawDirectionalLight");

        GL_Set2D();

        GL_BindVAO(r_empty_vao);

        vec3_t angles = {args->angles[0], args->angles[1], args->angles[2]};
        vec3_t origin = {args->origin[0], args->origin[1], args->origin[2]};

        vec3_t v_forward{}, v_right{}, v_up{};
        AngleVectors(angles, v_forward, v_right, v_up);

        dlight_program_t prog = {0};
        R_UseDLightProgram(DLightProgramState, &prog);

        if (prog.u_lightdir != -1)
        {
            glUniform3f(prog.u_lightdir, v_forward[0], v_forward[1], v_forward[2]);
        }
        if (prog.u_lightright != -1)
        {
            glUniform3f(prog.u_lightright, v_right[0], v_right[1], v_right[2]);
        }
        if (prog.u_lightup != -1)
        {
            glUniform3f(prog.u_lightup, v_up[0], v_up[1], v_up[2]);
        }
        if (prog.u_lightpos != -1)
        {
            glUniform3f(prog.u_lightpos, args->origin[0], args->origin[1], args->origin[2]);
        }
        if (prog.u_lightcolor != -1)
        {
            glUniform3f(prog.u_lightcolor, args->color[0], args->color[1], args->color[2]);
        }
        if (prog.u_lightambient != -1)
        {
            glUniform1f(prog.u_lightambient, args->ambient);
        }
        if (prog.u_lightdiffuse != -1)
        {
            glUniform1f(prog.u_lightdiffuse, args->diffuse);
        }
        if (prog.u_lightspecular != -1)
        {
            glUniform1f(prog.u_lightspecular, args->specular);
        }
        if (prog.u_lightspecularpow != -1)
        {
            glUniform1f(prog.u_lightspecularpow, args->specularpow);
        }

        if (prog.u_lightSize != -1)
        {
            glUniform1f(prog.u_lightSize, args->size);
        }

        if ((DLightProgramState & DLIGHT_STATIC_SHADOW_TEXTURE_ENABLED) && pStaticShadowTexture)
        {
            if (prog.u_staticShadowTexel != -1)
            {
                glUniform2f(prog.u_staticShadowTexel, pStaticShadowTexture->GetTextureSize(), 1.0f / (float)pStaticShadowTexture->GetTextureSize());
            }

            if (prog.u_staticShadowMatrix != -1)
            {
                glUniformMatrix4fv(prog.u_staticShadowMatrix, 1, false, (float*)pStaticShadowTexture->GetShadowMatrix(0));
            }

            GL_BindTextureUnit(DSHADE_BIND_STATIC_SHADOW_TEXTURE, GL_TEXTURE_2D, pStaticShadowTexture->GetDepthTexture());
        }

        if ((DLightProgramState & DLIGHT_CSM_SHADOW_TEXTURE_ENABLED) && pDynamicShadowTexture)
        {
            if (prog.u_csmMatrices != -1)
            {
                glUniformMatrix4fv(prog.u_csmMatrices, 4, GL_FALSE, (float*)pDynamicShadowTexture->GetShadowMatrix(0));
            }

            if (prog.u_csmDistances != -1)
            {
                glUniform4f(prog.u_csmDistances,
                            pDynamicShadowTexture->GetCSMDistance(0),
                            pDynamicShadowTexture->GetCSMDistance(1),
                            pDynamicShadowTexture->GetCSMDistance(2),
                            pDynamicShadowTexture->GetCSMDistance(3));
            }

            if (prog.u_csmTexel != -1)
            {
                // CSM now uses texture array: 4096x4096x4, each layer is full 4096x4096
                glUniform2f(prog.u_csmTexel, pDynamicShadowTexture->GetTextureSize(), 1.0f / (float)pDynamicShadowTexture->GetTextureSize());
            }

            GL_BindTextureUnit(DSHADE_BIND_CSM_TEXTURE, GL_TEXTURE_2D_ARRAY, pDynamicShadowTexture->GetDepthTexture());
        }

        // Automatic sunlight is already baked into the BSP. Attenuate it
        // before adding the local lights, and preserve the lightmap alpha.
        if (args->bBakedSun)
            glBlendFuncSeparate(GL_ZERO, GL_ONE_MINUS_SRC_COLOR, GL_ZERO, GL_ONE);

        const uint32_t indices[] = {0, 1, 2, 2, 3, 0};
        glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, indices);

        if (args->bBakedSun)
            glBlendFunc(GL_ONE, GL_ONE);

        if ((DLightProgramState & DLIGHT_CSM_SHADOW_TEXTURE_ENABLED) && pDynamicShadowTexture)
        {
            GL_BindTextureUnit(DSHADE_BIND_CSM_TEXTURE, GL_TEXTURE_2D_ARRAY, 0);
        }

        if ((DLightProgramState & DLIGHT_STATIC_SHADOW_TEXTURE_ENABLED) && pStaticShadowTexture)
        {
            GL_BindTextureUnit(DSHADE_BIND_STATIC_SHADOW_TEXTURE, GL_TEXTURE_2D, 0);
        }

        GL_UseProgram(0);

        GL_BindVAO(0);

        GL_Finish2D();

        GL_EndDebugGroup();
    };

    R_IterateVisibleDynamicLights(PointLightCallback, SpotLightCallback, DirectionalLightCallback, nullptr);

    glDisable(GL_BLEND);

    GL_BindTextureUnit(DSHADE_BIND_CONE_TEXTURE, GL_TEXTURE_2D, 0);

    GL_BindTextureUnit(DSHADE_BIND_STENCIL_TEXTURE, GL_TEXTURE_2D, 0);

    GL_BindTextureUnit(DSHADE_BIND_DEPTH_TEXTURE, GL_TEXTURE_2D, 0);

    GL_BindTextureUnit(DSHADE_BIND_SPECULAR_TEXTURE, GL_TEXTURE_2D, 0);

    GL_BindTextureUnit(DSHADE_BIND_WORLDNORM_TEXTURE, GL_TEXTURE_2D, 0);

    GL_BindTextureUnit(DSHADE_BIND_LIGHTMAP_TEXTURE, GL_TEXTURE_2D, 0);

    GL_BindTextureUnit(DSHADE_BIND_DIFFUSE_TEXTURE, GL_TEXTURE_2D, 0);

    GL_EndDebugGroup();
}

/*
	Purpose : final shading pass that blits colors from s_GBufferFBO to dst, also blits depth and stencil.
*/

void R_FinalShadingPass(FBO_Container_t* dst)
{
    //Write GBuffer depth and stencil buffer into dst framebuffer
    GL_BlitFrameBufferToFrameBufferDepthStencil(&s_GBufferFBO, dst);

    GL_BeginDebugGroupFormat("R_FinalShadingPass - write to %s", GL_GetFrameBufferName(dst));

    //Re-enable depth write
    glDepthMask(GL_TRUE);

    GL_BindFrameBuffer(dst);

    GL_Set2DEx(0, 0, dst->iWidth, dst->iHeight);

    //Only draw color0 channel
    glDrawBuffer(GL_COLOR_ATTACHMENT0 + 0);

    //No blend for final shading pass
    glDisable(GL_BLEND);

    program_state_t FinalProgramState = 0;

    if (R_IsRenderingFog())
    {
        if (r_fog_mode == GL_LINEAR)
            FinalProgramState |= DFINAL_LINEAR_FOG_ENABLED;
        else if (r_fog_mode == GL_EXP)
            FinalProgramState |= DFINAL_EXP_FOG_ENABLED;
        else if (r_fog_mode == GL_EXP2)
            FinalProgramState |= DFINAL_EXP2_FOG_ENABLED;
    }

    if ((int)r_wsurf_sky_fog->value > 0)
    {
        FinalProgramState |= DFINAL_SKY_FOG_ENABLED;
    }

    if ((int)r_ssr->value > 0)
    {
        FinalProgramState |= DFINAL_SSR_ENABLED;

        if (r_ssr_adaptive_step->GetValue())
            FinalProgramState |= DFINAL_SSR_ADAPTIVE_STEP_ENABLED;

        if (r_ssr_exponential_step->GetValue())
            FinalProgramState |= DFINAL_SSR_EXPONENTIAL_STEP_ENABLED;

        if (r_ssr_binary_search->GetValue())
            FinalProgramState |= DFINAL_SSR_BINARY_SEARCH_ENABLED;
    }

    if (r_linear_fog_shift->value > 0)
    {
        FinalProgramState |= DFINAL_LINEAR_FOG_SHIFT_ENABLED;
    }

    R_UseDFinalProgram(FinalProgramState, NULL);

    GL_BindVAO(r_empty_vao);

    //Texture unit 0 = GBuffer texture array
    GL_BindTextureUnit(DFINAL_BIND_DIFFUSE_TEXTURE, GL_TEXTURE_2D, s_GBufferFBO.s_hBackBufferTex);

    //Texture unit 1 = GBuffer lightmap array
    GL_BindTextureUnit(DFINAL_BIND_LIGHTMAP_TEXTURE, GL_TEXTURE_2D, s_GBufferFBO.s_hBackBufferTex2);

    //Texture unit 2 = GBuffer worldnorm array
    GL_BindTextureUnit(DFINAL_BIND_WORLDNORM_TEXTURE, GL_TEXTURE_2D, s_GBufferFBO.s_hBackBufferTex3);

    //Texture unit 3 = GBuffer specular array
    GL_BindTextureUnit(DFINAL_BIND_SPECULAR_TEXTURE, GL_TEXTURE_2D, s_GBufferFBO.s_hBackBufferTex4);

    //Texture unit 4 = Depth texture
    GL_BindTextureUnit(DFINAL_BIND_DEPTH_TEXTURE, GL_TEXTURE_2D, GL_GetFrameBufferDepthTexture(&s_GBufferFBO));

    //Texture unit 5 = Stencil texture
    GL_BindTextureUnit(DFINAL_BIND_STENCIL_TEXTURE, GL_TEXTURE_2D, s_GBufferFBO.s_hBackBufferStencilView);

    glDrawArrays(GL_TRIANGLES, 0, 3);

    //Texture unit 5 = Stencil texture
    GL_BindTextureUnit(DFINAL_BIND_STENCIL_TEXTURE, GL_TEXTURE_2D, 0);

    //Texture unit 4 = Depth texture
    GL_BindTextureUnit(DFINAL_BIND_DEPTH_TEXTURE, GL_TEXTURE_2D, 0);

    //Texture unit 3 = GBuffer specular array
    GL_BindTextureUnit(DFINAL_BIND_SPECULAR_TEXTURE, GL_TEXTURE_2D, 0);

    //Texture unit 2 = GBuffer worldnorm array
    GL_BindTextureUnit(DFINAL_BIND_WORLDNORM_TEXTURE, GL_TEXTURE_2D, 0);

    //Texture unit 1 = GBuffer lightmap array
    GL_BindTextureUnit(DFINAL_BIND_LIGHTMAP_TEXTURE, GL_TEXTURE_2D, 0);

    //Texture unit 0 = GBuffer texture array
    GL_BindTextureUnit(DFINAL_BIND_DIFFUSE_TEXTURE, GL_TEXTURE_2D, 0);

    GL_BindVAO(0);

    GL_UseProgram(0);

    GL_Finish2D();

    GL_EndDebugGroup();
}

void R_EndRenderGBuffer(FBO_Container_t* dst)
{
    if (R_IsAmbientOcclusionEnabled())
    {
        R_LinearizeDepth(&s_GBufferFBO, &s_DepthLinearFBO);
        R_AmbientOcclusion(&s_DepthLinearFBO, &s_GBufferFBO);
    }

    R_LightShadingPass();

    R_FinalShadingPass(dst);

    r_draw_gbuffer = false;
    gbuffer_mask   = -1;
}

void R_BlitGBufferToFrameBuffer(FBO_Container_t* dst, bool color, bool depth, bool stencil)
{
    if (depth && stencil)
    {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dst->s_hBackBufferFBO);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, s_GBufferFBO.s_hBackBufferFBO);
        glBlitFramebuffer(0, 0, s_GBufferFBO.iWidth, s_GBufferFBO.iHeight, 0, 0, dst->iWidth, dst->iHeight, GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT, GL_NEAREST);
    }
    else if (depth && !stencil)
    {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dst->s_hBackBufferFBO);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, s_GBufferFBO.s_hBackBufferFBO);
        glBlitFramebuffer(0, 0, s_GBufferFBO.iWidth, s_GBufferFBO.iHeight, 0, 0, dst->iWidth, dst->iHeight, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    }
    else if (!depth && stencil)
    {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dst->s_hBackBufferFBO);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, s_GBufferFBO.s_hBackBufferFBO);
        glBlitFramebuffer(0, 0, s_GBufferFBO.iWidth, s_GBufferFBO.iHeight, 0, 0, dst->iWidth, dst->iHeight, GL_STENCIL_BUFFER_BIT, GL_NEAREST);
    }

    //Shading pass
    GL_BindFrameBuffer(dst);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);

    if (color)
    {
        //No blend for final shading pass
        glDisable(GL_BLEND);

        program_state_t FinalProgramState = 0;

        //Setup final program
        R_UseDFinalProgram(FinalProgramState, NULL);

        GL_BindVAO(r_empty_vao);

        //Texture unit 0 = GBuffer diffuse color
        GL_BindTextureUnit(DFINAL_BIND_DIFFUSE_TEXTURE, GL_TEXTURE_2D, s_GBufferFBO.s_hBackBufferTex);

        //Texture unit 1 = GBuffer lightmap array
        GL_BindTextureUnit(DFINAL_BIND_LIGHTMAP_TEXTURE, GL_TEXTURE_2D, s_GBufferFBO.s_hBackBufferTex2);

        //Texture unit 2 = GBuffer worldnorm array
        GL_BindTextureUnit(DFINAL_BIND_WORLDNORM_TEXTURE, GL_TEXTURE_2D, s_GBufferFBO.s_hBackBufferTex3);

        //Texture unit 4 = GBuffer specular array
        GL_BindTextureUnit(DFINAL_BIND_SPECULAR_TEXTURE, GL_TEXTURE_2D, s_GBufferFBO.s_hBackBufferTex4);

        //Texture unit 4 = GBuffer depth texture
        GL_BindTextureUnit(DFINAL_BIND_DEPTH_TEXTURE, GL_TEXTURE_2D, GL_GetFrameBufferDepthTexture(&s_GBufferFBO));

        glDrawArrays(GL_TRIANGLES, 0, 3);

        //Disable texture unit 4 (GBuffer depth)
        GL_BindTextureUnit(DFINAL_BIND_DEPTH_TEXTURE, GL_TEXTURE_2D, 0);

        //Disable texture unit 3 (GBuffer specular)
        GL_BindTextureUnit(DFINAL_BIND_SPECULAR_TEXTURE, GL_TEXTURE_2D, 0);

        //Disable texture unit 2 (GBuffer worldnorm)
        GL_BindTextureUnit(DFINAL_BIND_WORLDNORM_TEXTURE, GL_TEXTURE_2D, 0);

        //Disable texture unit 1 (GBuffer lightmap)
        GL_BindTextureUnit(DFINAL_BIND_LIGHTMAP_TEXTURE, GL_TEXTURE_2D, 0);

        //Switch back to texture unit 0 (GBuffer diffuse)
        GL_BindTextureUnit(DFINAL_BIND_DIFFUSE_TEXTURE, GL_TEXTURE_2D, 0);

        GL_BindVAO(0);

        GL_UseProgram(0);
    }
}

/*
	Purpose: Get CDynamicLight at given slot, allocate one if no dynamic light is available.
*/
std::shared_ptr<CDynamicLight> R_GetEngineDynamicLight(int index)
{
    if (g_EngineDynamicLights[index])
    {
        return g_EngineDynamicLights[index];
    }

    std::shared_ptr<CDynamicLight> dynamicLight = std::make_shared<CDynamicLight>();

    g_EngineDynamicLights[index] = dynamicLight;

    return dynamicLight;
}

static std::optional<pmtrace_t> R_TraceFlashlight(vec3_t origin, vec3_t end, int flags)
{
    const bool isNewSvEngine = g_iEngineType == ENGINE_SVENGINE && g_dwEngineBuildnum >= 10152;
    const auto traceLine     = isNewSvEngine ? (pmove_10152 ? pmove_10152->PM_PlayerTrace : nullptr) : (pmove ? pmove->PM_PlayerTrace : nullptr);
    if (!traceLine)
        return std::nullopt;

    // Trace with the point hull and restore the movement API's hull afterward.
    auto&     useHull   = isNewSvEngine ? pmove_10152->usehull : pmove->usehull;
    const int savedHull = useHull;
    useHull             = 2;
    const auto trace    = traceLine(origin, end, flags, -1);
    useHull             = savedHull;
    return trace;
}

static bool R_SetupFlashlight(CDynamicLight& light, color24 color, const cl_entity_t* player, float distance, float strength = 1, bool allowCloseImpact = false)
{
    if (!(distance > 0.1f))
        return false;

    vec3_t origin, angles;
    vec3_t forward, right, up;

    if (player == gEngfuncs.GetLocalPlayer() && R_IsRenderingFirstPersonView())
    {
        VectorCopy((*r_refdef.viewangles), angles);
        AngleVectors(angles, forward, right, up);

        bool usingAttachment = false;
        if (cl_viewent && cl_viewent->model && r_flashlight_attachment->GetValue() > 0)
        {
            const int  attachmentIndex = math_clamp((int)r_flashlight_attachment->GetValue(), 1, 4) - 1;
            const auto studiohdr       = (studiohdr_t*)IEngineStudio.Mod_Extradata(cl_viewent->model);
            if (studiohdr && attachmentIndex < studiohdr->numattachments)
            {
                VectorCopy(cl_viewent->attachment[attachmentIndex], origin);
                usingAttachment = true;
            }
        }

        if (!usingAttachment)
        {
            VectorCopy((*r_refdef.vieworg), origin);
            VectorMA(origin, 2, up, origin);
            VectorMA(origin, cl_righthand && cl_righthand->value > 0 ? 10 : -10, right, origin);
        }
    }
    else
    {
        VectorCopy(player->angles, angles);
        angles[0] *= -3.0f;
        AngleVectors(angles, forward, right, up);

        VectorCopy(player->origin, origin);
        VectorMA(origin, 8, up, origin);
        VectorMA(origin, 10, right, origin);
    }

    vec3_t end;
    VectorMA(origin, distance, forward, end);
    // Keep the lamp at its original attachment. For a confirmed nearby
    // impact, studio hulls and a short clear ray do not cancel the beam.
    const int  flags = PM_GLASS_IGNORE | (allowCloseImpact ? PM_STUDIO_IGNORE : 0);
    const auto trace = R_TraceFlashlight(origin, end, flags);
    if (!trace || trace->startsolid || trace->allsolid ||
        (!allowCloseImpact && trace->fraction * distance < r_flashlight_min_distance->GetValue()))
        return false;

    light.type                = DynamicLightType_Spot;
    light.source_entity_index = player->index;
    light.distance            = distance;
    light.coneAngle           = r_flashlight_cone_degree->GetValue() * M_PI / 360;
    light.size                = distance * tanf(light.coneAngle);
    VectorCopy(origin, light.origin);
    VectorCopy(angles, light.angles);
    light.color[0] = color.r * strength / 255.0f;
    light.color[1] = color.g * strength / 255.0f;
    light.color[2] = color.b * strength / 255.0f;

    light.ambient     = r_flashlight_ambient->GetValue();
    light.diffuse     = r_flashlight_diffuse->GetValue();
    light.specular    = r_flashlight_specular->GetValue();
    light.specularpow = r_flashlight_specularpow->GetValue();

    light.static_shadow_size  = 0;
    light.dynamic_shadow_size = 256;
    light.shadow              = 1;
    return true;
}

/*
	Purpose: Map cl_dlights array to g_EngineDynamicLights
*/
void R_ProcessEngineDynamicLights()
{
    int max_dlight = EngineGetMaxDLights();

    if (g_EngineDynamicLights.size() < max_dlight)
    {
        g_EngineDynamicLights.resize(max_dlight);
    }

    dlight_t* dl      = cl_dlights;
    float     curtime = (*cl_time);

    for (int i = 0; i < max_dlight; i++, dl++)
    {
        std::shared_ptr<CDynamicLight> dynamicLight = R_GetEngineDynamicLight(i);

        if (dl->die < curtime || !dl->radius)
        {
            dynamicLight->type = DynamicLightType_Unknown;
            continue;
        }

        if (const auto player = R_GetEngineFlashlightPlayer(dl))
        {
            if (!R_SetupFlashlight(*dynamicLight, dl->color, player, r_flashlight_distance->GetValue()))
                dynamicLight->type = DynamicLightType_Unknown;
            continue;
        }

        dynamicLight->type = DynamicLightType_Point;

        dynamicLight->size = math_clamp(dl->radius, 0, 999999);
        VectorCopy(dl->origin, dynamicLight->origin);
        dynamicLight->color[0] = dl->color.r / 255.0f;
        dynamicLight->color[1] = dl->color.g / 255.0f;
        dynamicLight->color[2] = dl->color.b / 255.0f;

        dynamicLight->ambient     = r_dynlight_ambient->GetValue();
        dynamicLight->diffuse     = r_dynlight_diffuse->GetValue();
        dynamicLight->specular    = r_dynlight_specular->GetValue();
        dynamicLight->specularpow = r_dynlight_specularpow->GetValue();

        dynamicLight->static_shadow_size  = 0;
        dynamicLight->dynamic_shadow_size = 0;
        dynamicLight->shadow              = 0;
    }
}

static std::optional<AdaptiveFlashlight::AimHit> R_TraceAdaptiveFlashlightAim(vec3_t eye, const vec3_t forward, float distance, int localIndex)
{
    vec3_t      end;
    const float length = math_clamp(distance, AdaptiveFlashlight::CloseImpactDistance, AdaptiveFlashlight::MaxAimDistance);
    VectorMA(eye, length, forward, end);
    const auto trace = R_TraceFlashlight(eye, end, PM_GLASS_IGNORE | PM_STUDIO_BOX);
    if (!trace || !(trace->fraction >= 0 && trace->fraction < 1))
        return std::nullopt;

    const float*               endpos = trace->startsolid ? eye : trace->endpos;
    AdaptiveFlashlight::AimHit hit{{endpos[0], endpos[1], endpos[2]}, trace->startsolid ? 0.0f : trace->fraction * length};
    if (pmove && trace->ent > 0 && trace->ent < pmove->numphysent && trace->ent < MAX_PHYSENTS)
    {
        const auto& entity = pmove->physents[trace->ent];
        if (entity.player && entity.info != localIndex)
            hit.playerOrigin = std::array<float, 3>{entity.origin[0], entity.origin[1], entity.origin[2]};
    }
    if (trace->startsolid && !hit.playerOrigin)
        return std::nullopt;
    return hit;
}

static bool R_UpdateAdaptiveFlashlight(std::array<AdaptiveFlashlight::Sample, MAX_DLIGHTS>& samples)
{
    const auto localPlayer = gEngfuncs.GetLocalPlayer();
    if (!localPlayer || r_params.maxclients <= 1 || r_params.health <= 0 ||
        r_params.spectator || r_params.intermission || r_params.demoplayback)
    {
        R_ResetAdaptiveFlashlight();
        return false;
    }
    if (!s_AdaptiveFlashlightEnabled || s_AdaptiveFlashlightEnabled->value < 1 ||
        !R_FlashlightSpotlightsEnabled() || *cl_viewentity != localPlayer->index || !R_IsRenderingFirstPersonView())
        return false;

    bool nativeFlashlight = false;
    for (size_t i = 0; i < g_EngineDynamicLights.size() && i < samples.size(); ++i)
    {
        const auto& light = g_EngineDynamicLights[i];
        if (!light)
            continue;
        // Keep the identified beam and still check for a duplicate point light.
        if (light->type == DynamicLightType_Spot && light->source_entity_index == localPlayer->index)
        {
            nativeFlashlight = true;
            continue;
        }

        const auto& dl = cl_dlights[i];
        if (light->type != DynamicLightType_Point || dl.key != 0 || dl.minlight != 0 || dl.dark)
            continue;

        const auto rgb = (static_cast<std::uint32_t>(dl.color.r) << 16) | (static_cast<std::uint32_t>(dl.color.g) << 8) | dl.color.b;
        samples[i]     = {{dl.origin[0], dl.origin[1], dl.origin[2]}, dl.die, dl.radius, dl.decay, rgb};
    }

    vec3_t eye, forward, right, up;
    VectorAdd(r_params.simorg, r_params.viewheight, eye);
    AngleVectors(r_params.cl_viewangles, forward, right, up);
    const double                              now                = *cl_time;
    const float                               configuredDistance = r_flashlight_distance->GetValue();
    std::optional<AdaptiveFlashlight::AimHit> hit;
    if (s_AdaptiveFlashlightTracker.ShouldTrack(now))
    {
        // A short ray is still needed for placement near an obstruction. Only
        // extend it to find a distant impact when aim is used for attribution.
        const float traceDistance = s_AdaptiveFlashlightTracker.NeedsFullAimTrace(now, samples) ? configuredDistance : AdaptiveFlashlight::CloseImpactDistance;
        hit                       = R_TraceAdaptiveFlashlightAim(eye, forward, traceDistance, localPlayer->index);
    }
    const auto beam = s_AdaptiveFlashlightTracker.Update(now, samples, eye, forward, hit);
    if (nativeFlashlight || !beam)
        return true;

    if (!s_AdaptiveFlashlight)
        s_AdaptiveFlashlight = std::make_shared<CDynamicLight>();

    // Draw at the current camera even while the next light sample is in flight.
    const float   distance    = min(beam->reach.value_or(configuredDistance), configuredDistance);
    const color24 color       = {static_cast<unsigned char>(beam->rgb >> 16), static_cast<unsigned char>(beam->rgb >> 8), static_cast<unsigned char>(beam->rgb)};
    const bool    closeImpact = hit && hit->distance <= AdaptiveFlashlight::CloseImpactDistance;
    if (R_SetupFlashlight(*s_AdaptiveFlashlight, color, localPlayer, distance, beam->strength, closeImpact))
        R_AddVisibleDynamicLight(s_AdaptiveFlashlight);
    return true;
}

void R_AddVisibleEngineDynamicLights(bool checkAdaptiveFlashlight)
{
    std::array<AdaptiveFlashlight::Sample, MAX_DLIGHTS> samples{};
    const bool                                          tracking = checkAdaptiveFlashlight && R_UpdateAdaptiveFlashlight(samples);

    for (size_t i = 0; i < g_EngineDynamicLights.size(); ++i)
    {
        if (tracking && i < samples.size() && s_AdaptiveFlashlightTracker.ShouldSuppress(samples[i], *cl_time))
            continue;
        if (g_EngineDynamicLights[i])
            R_AddVisibleDynamicLight(g_EngineDynamicLights[i]);
    }
}
