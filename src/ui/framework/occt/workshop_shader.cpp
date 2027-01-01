#include "workshop_shader.hpp"

#include <Graphic3d_ShaderObject.hxx>
#include <NCollection_Vec2.hxx>
#include <NCollection_Vec3.hxx>

namespace ui::framework::occt
{
    namespace
    {
        // Kept to what the oldest GLSL has (1.10): OCCT adds no #version on a
        // context that is not a core one. No whole number stands for a real one.
        constexpr const char* kVertex = R"glsl(
THE_SHADER_OUT vec3 vPosition;
THE_SHADER_OUT vec3 vNormal;
THE_SHADER_OUT vec4 vMaterial;
THE_SHADER_OUT vec4 vLight;
THE_SHADER_OUT vec3 vEye;

void main()
{
    vPosition = occVertex.xyz;
    vNormal   = occNormal;
    vMaterial = occTexCoord;
    vLight    = occVertColor;
    vec4 eye  = occModelWorldMatrixInverse * (occWorldViewMatrixInverse * vec4(0.0, 0.0, 0.0, 1.0));
    vEye      = eye.xyz / eye.w;
    gl_Position = occProjectionMatrix * (occWorldViewMatrix * (occModelWorldMatrix * vec4(occVertex.xyz, 1.0)));
}
)glsl";

        constexpr const char* kFragment = R"glsl(
THE_SHADER_IN vec3 vPosition;
THE_SHADER_IN vec3 vNormal;
THE_SHADER_IN vec4 vMaterial;
THE_SHADER_IN vec4 vLight;
THE_SHADER_IN vec3 vEye;

float hash(in vec2 p)
{
    vec2 q = fract(p * vec2(0.1031, 0.11369));
    q += dot(q, q.yx + 19.19);
    return fract((q.x + q.y) * q.x);
}

float noise(in vec2 p)
{
    vec2 cell = floor(p);
    vec2 at   = fract(p);
    at = at * at * (3.0 - 2.0 * at);
    return mix(mix(hash(cell), hash(cell + vec2(1.0, 0.0)), at.x),
               mix(hash(cell + vec2(0.0, 1.0)), hash(cell + vec2(1.0, 1.0)), at.x), at.y);
}

// How much of a pattern that changes every unit of x is left once it is drawn that small.
float detail(in float perPixel)
{
    return 1.0 - smoothstep(0.35, 1.0, perPixel);
}

// A line at every whole x, `half` a unit wide on each side; their average from afar.
float lines(in float x, in float halfWidth)
{
    float perPixel = fwidth(x);
    float off      = abs(fract(x + 0.5) - 0.5);
    float line     = 1.0 - smoothstep(halfWidth - 0.5 * perPixel, halfWidth + perPixel, off);
    return mix(2.0 * halfWidth, line, detail(perPixel * 1.5));
}

// The windows as seen at a point of their wall (y, z): 1 through a pane, 0 on a frame or the wall.
float panes(in vec2 at, in float blur)
{
    float y     = at.x - uWindowFirst.x;
    float which = clamp(floor(y / uWindowPitch), 0.0, uWindowCount - 1.0);
    vec2  size  = uWindowSize;
    vec2  p     = vec2(y - which * uWindowPitch, at.y - uWindowFirst.y);
    vec2  edge  = smoothstep(vec2(40.0 - blur), vec2(40.0 + blur), p) * smoothstep(vec2(40.0 - blur), vec2(40.0 + blur), size - p);
    vec2  pane  = size / vec2(4.0, 3.0);
    vec2  bar   = abs(fract(p / pane + 0.5) - 0.5) * pane;
    float wide  = 17.0 + blur;
    vec2  open  = mix(vec2(1.0), smoothstep(vec2(17.0 - blur), vec2(wide), bar), clamp(34.0 / wide, 0.0, 1.0));
    return edge.x * edge.y * open.x * open.y;
}

// What of the sun gets through the windows to a point.
float sunAt(in vec3 p)
{
    float reach = (uRoomMin.x - p.x) / uSun.x;
    return panes(p.yz + uSun.yz * reach, 2.0 + 0.0075 * reach);
}

// What shines in a surface: the lamps and the windows, and the walls around them.
vec3 mirrored(in vec3 p, in vec3 way, in float rough)
{
    vec3 seen = uAround * (0.55 + 0.45 * way.z);
    if (way.z > 0.03 && p.z < uLampsAt.z)
    {
        float reach = (uLampsAt.z - p.z) / way.z;
        vec2  q     = p.xy + way.xy * reach - uLampsAt.xy;
        vec2  n     = clamp(floor(q / uLampsPitch + 0.5), vec2(0.0), uLampsCount - 1.0);
        vec2  off   = abs(q - n * uLampsPitch);
        float blur  = 8.0 + reach * rough;
        vec2  on    = 1.0 - smoothstep(uLampsHalf - blur, uLampsHalf + blur, off);
        float left  = uLampsHalf.y / (uLampsHalf.y + 0.6 * blur);
        seen += uLamps * (on.x * on.y * left * left * smoothstep(0.03, 0.2, way.z));
    }
    if (way.x < -0.03)
    {
        float reach = (uRoomMin.x - p.x) / way.x;
        seen += uSky * (panes(p.yz + way.yz * reach, 8.0 + reach * rough) * smoothstep(0.03, 0.2, -way.x));
    }
    return seen;
}

vec3 planks(in vec3 p, in vec3 colour)
{
    float row    = floor(p.y / 94.0);
    float shift  = hash(vec2(row, 3.0));
    float along  = p.x / 900.0 + shift * 7.0;
    float which  = hash(vec2(row, floor(along)) + 11.0);
    float across = p.y / 94.0;
    vec2  grain  = vec2(p.x * 0.0035 + which * 40.0, p.y * 0.16 + which * 90.0);
    float broad  = noise(grain + vec2(0.0, 1.6 * noise(vec2(p.x * 0.006, p.y * 0.02 + which * 9.0))));
    float fine   = noise(vec2(p.x * 0.02 + which * 9.0, p.y * 1.35)) - 0.5;
    float tone   = 0.72 + 0.34 * which + 0.30 * (broad - 0.5) * detail(fwidth(grain.y) * 0.8) + 0.16 * fine * detail(fwidth(p.y) * 1.4);
    float joint  = max(lines(across, 0.005), lines(along, 0.0006));
    return colour * tone * mix(vec3(1.0), vec3(0.93, 0.84, 0.74), which * 0.8) * (1.0 - 0.6 * joint);
}

vec3 tone(in vec3 light)
{
    vec3 x = light * uExposure;
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

void main()
{
    if (occFragEarlyReturn())
        return;

    vec3  p      = vPosition;
    vec3  n      = normalize(vNormal);
    vec3  toEye  = normalize(vEye - p);
    vec3  colour = vMaterial.rgb;
    float kind   = floor(vMaterial.a + 0.01);
    float gloss  = clamp((fract(vMaterial.a + 0.01) - 0.11) / 0.8, 0.0, 1.0);

    // Finish::Light and Finish::Sky
    if (kind > 5.5 && kind < 7.5)
    {
        vec3 shown = colour;
        if (kind > 6.5)
        {
            float up = clamp((p.z - uWindowFirst.y) / uWindowSize.y, 0.0, 1.0);
            shown = mix(colour * uHorizon, colour, smoothstep(0.0, 0.75, up));
        }
        occSetFragColor(vec4(tone(shown), 1.0));
        return;
    }

    vec3 light = vLight.rgb * vLight.rgb * uBrightest;
    if (uSunLight.x > 0.0 && vLight.a > 0.0)
        light += uSunLight * (max(dot(n, uSun), 0.0) * vLight.a * sunAt(p));

    float metal = 0.0;
    float rough = 0.55 - 0.5 * gloss;
    if (kind < 0.5) // Finish::Plain
    {
    }
    else if (kind < 1.5) // Finish::Wood
    {
        colour = planks(p, colour);
    }
    else if (kind < 2.5) // Finish::Concrete
    {
        float stain = noise(p.xy * 0.0017) * 0.6 + noise(p.xy * 0.0061 + 17.0) * 0.4;
        float grit  = noise(p.xy * 0.05) * 0.6 + noise(p.xy * 0.19) * 0.4 * detail(fwidth(p.x) * 0.19);
        float joint = max(lines((p.x - uRoomMin.x) / 2000.0, 0.0016), lines((p.y - uRoomMin.y) / 2133.3, 0.0015));
        colour *= (0.74 + 0.42 * stain + 0.13 * (grit - 0.5)) * (1.0 - 0.55 * joint);
        gloss  *= 0.55 + 0.6 * stain;
        rough   = 0.05 + 0.10 * (1.0 - stain);
    }
    else if (kind < 3.5) // Finish::Plaster
    {
        colour *= 0.97 + 0.06 * noise((p.xy + p.yz) * 0.01);
    }
    else if (kind < 4.5) // Finish::Plate
    {
        if (n.z > 0.95)
        {
            float coarse = max(lines(p.x / 50.0, 0.007), lines(p.y / 50.0, 0.007));
            float fine   = max(lines(p.x / 10.0, 0.016), lines(p.y / 10.0, 0.016));
            float tiny   = max(lines(p.x, 0.02), lines(p.y, 0.02)) * (1.0 - smoothstep(0.03, 0.09, fwidth(p.x) + fwidth(p.y)));
            float grain  = hash(floor(p.xy * 3.0)) - 0.5;
            colour *= 1.0 + 0.5 * grain * detail(fwidth(p.x) * 4.0);
            colour  = mix(colour, vec3(0.62, 0.64, 0.66), max(0.55 * coarse, max(0.2 * fine, 0.08 * tiny)));
        }
    }
    else if (kind < 5.5) // Finish::Metal
    {
        metal = 1.0;
    }
    else if (kind < 8.5) // Finish::Pegboard
    {
        if (abs(n.y) > 0.5)
        {
            vec2  cell = (fract(p.xz / 25.4) - 0.5) * 25.4;
            float wide = fwidth(p.x) + fwidth(p.z);
            float hole = 1.0 - smoothstep(3.0 - 0.5 * wide, 3.0 + 0.7 * wide, length(cell));
            colour *= 1.0 - 0.88 * mix(0.045, hole, detail(wide / 9.0));
        }
    }
    else if (kind < 9.5) // Finish::Strands, around Z
    {
        colour *= 1.0 - 0.5 * lines(p.z / 1.75, 0.16);
    }
    else if (kind < 10.5) // Finish::StrandsAroundX
    {
        colour *= 1.0 - 0.5 * lines(p.x / 1.75, 0.16);
    }
    else // Finish::Ruler: its own X and Y are in the colour
    {
        vec2  own  = vMaterial.rg;
        float tall = own.y / 15.0;
        float mark = lines(own.x, 0.09) * step(0.55, tall);
        mark = max(mark, lines(own.x / 5.0, 0.025) * step(0.35, tall));
        mark = max(mark, lines(own.x / 10.0, 0.016) * step(0.05, tall));
        colour = vec3(0.56, 0.58, 0.60) * (1.0 - 0.85 * mark);
        metal  = 0.6;
    }

    vec3  bounced = reflect(-toEye, n);
    float facing  = max(dot(n, toEye), 0.0);
    float rim     = pow(1.0 - facing, 5.0);
    vec3  shine   = mix(vec3(0.04 + 0.5 * rim), colour + (1.0 - colour) * rim, metal) * (metal > 0.0 ? 1.0 : gloss);
    // Where little light gets, little shines either.
    float open    = clamp(dot(light, vec3(0.4)) * 1.3, 0.0, 1.0);
    vec3  shown   = colour * light * (1.0 - 0.75 * metal) + shine * mirrored(p, bounced, rough) * open;
    vec3  final   = tone(shown);
    final += (hash(gl_FragCoord.xy) - 0.5) * 0.004 * (0.25 + final); // no bands where light fades slowly
    occSetFragColor(vec4(final, 1.0));
}
)glsl";

        constexpr const char* kShadowVertex = R"glsl(
THE_SHADER_OUT float vDensity;

void main()
{
    vDensity    = occVertColor.a;
    gl_Position = occProjectionMatrix * (occWorldViewMatrix * (occModelWorldMatrix * vec4(occVertex.xyz, 1.0)));
}
)glsl";

        constexpr const char* kShadowFragment = R"glsl(
THE_SHADER_IN float vDensity;

void main()
{
    if (occFragEarlyReturn())
        return;
    occSetFragColor(vec4(0.0, 0.0, 0.0, vDensity));
}
)glsl";

        NCollection_Vec3<float> toVec3(const application::service::Vec3& v)
        {
            return NCollection_Vec3<float>(static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)); // NOLINT(modernize-return-braced-init-list): explicit
        }

        NCollection_Vec2<float> toVec2(double x, double y)
        {
            return NCollection_Vec2<float>(static_cast<float>(x), static_cast<float>(y)); // NOLINT(modernize-return-braced-init-list): explicit
        }

        occ::handle<Graphic3d_ShaderProgram> program(const char* id, const TCollection_AsciiString& vertex, const TCollection_AsciiString& fragment)
        {
            const occ::handle<Graphic3d_ShaderProgram> made = new Graphic3d_ShaderProgram();
            if (*id != '\0')
                made->SetId(id);
            made->AttachShader(Graphic3d_ShaderObject::CreateFromSource(Graphic3d_TOS_VERTEX, vertex));
            made->AttachShader(Graphic3d_ShaderObject::CreateFromSource(Graphic3d_TOS_FRAGMENT, fragment));
            return made;
        }

        constexpr const char* kUniforms = R"glsl(
uniform vec3  uRoomMin;
uniform vec3  uSun;
uniform vec3  uSunLight;
uniform vec3  uSky;
uniform vec3  uHorizon;
uniform vec2  uWindowFirst;
uniform vec2  uWindowSize;
uniform float uWindowPitch;
uniform float uWindowCount;
uniform vec3  uLampsAt;
uniform vec2  uLampsPitch;
uniform vec2  uLampsCount;
uniform vec2  uLampsHalf;
uniform vec3  uLamps;
uniform vec3  uAround;
uniform float uExposure;
uniform float uBrightest;
)glsl";
    } // namespace

    occ::handle<Graphic3d_ShaderProgram> makeWorkshopProgram(const application::service::Workshop& workshop)
    {
        // No name of its own: OCCT takes programs with the same one for the same, whatever their uniforms are.
        const auto  made    = program("", kVertex, TCollection_AsciiString(kUniforms) + kFragment);
        const auto& windows = workshop.windows;
        const auto& lamps   = workshop.lamps;
        const bool  evening = workshop.plan.isEvening;
        made->PushVariableVec3("uRoomMin", toVec3(workshop.room.min));
        made->PushVariableVec3("uSun", toVec3(workshop.sun.towards));
        made->PushVariableVec3("uSunLight", toVec3(workshop.sun.brightness));
        made->PushVariableVec3("uSky", toVec3(workshop.sky));
        made->PushVariableVec3("uHorizon", evening ? NCollection_Vec3<float>(3.4F, 1.9F, 1.0F) : NCollection_Vec3<float>(0.5F, 0.55F, 0.52F));
        made->PushVariableVec2("uWindowFirst", toVec2(windows.first, windows.bottom));
        made->PushVariableVec2("uWindowSize", toVec2(windows.width, windows.top - windows.bottom));
        made->PushVariableFloat("uWindowPitch", static_cast<float>(windows.pitch));
        made->PushVariableFloat("uWindowCount", static_cast<float>(windows.count));
        made->PushVariableVec3("uLampsAt", toVec3({lamps.first.x, lamps.first.y, lamps.z}));
        made->PushVariableVec2("uLampsPitch", toVec2(lamps.pitch.x, lamps.pitch.y));
        made->PushVariableVec2("uLampsCount", toVec2(lamps.alongX, lamps.alongY));
        made->PushVariableVec2("uLampsHalf", toVec2(lamps.half.x, lamps.half.y));
        made->PushVariableVec3("uLamps", toVec3(lamps.brightness * 0.5));
        made->PushVariableVec3("uAround", evening ? NCollection_Vec3<float>(0.42F, 0.36F, 0.3F) : NCollection_Vec3<float>(0.85F, 0.88F, 0.9F));
        made->PushVariableFloat("uExposure", evening ? 0.85F : 0.62F);
        made->PushVariableFloat("uBrightest", static_cast<float>(application::service::kBrightest));
        return made;
    }

    occ::handle<Graphic3d_ShaderProgram> makeShadowProgram()
    {
        return program("splinter3d_shadow", kShadowVertex, kShadowFragment);
    }
} // namespace ui::framework::occt
