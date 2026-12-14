// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once
// USD shading networks that read a texture, shared by the stage and Storm
// tests: a UsdPreviewSurface + UsdUVTexture network and MaterialX networks
// (UsdShade shaders with MaterialX node ids) ending in a standard_surface
// that only emits. (A lit surface: Storm's MaterialX shader setup assigns
// environment-lighting variables that unlit surfaces do not declare.)

#include <string>
#include <vector>

namespace test {

struct MtlxImageCase {
    const char *id;           // MaterialX node id of the image node
    const char *output;       // its output type
    const char *adapter;      // node converting the output to color3, or ""
    const char *colorSpace;   // colorSpace metadata on inputs:file, or ""
};

inline std::vector<MtlxImageCase> const &MtlxImageCases()
{
    static const std::vector<MtlxImageCase> cases = {
        {"ND_image_color3", "color3f", "", "srgb_texture"},
        {"ND_image_color3", "color3f", "", "lin_rec709"},
        {"ND_image_color3", "color3f", "", "raw"},
        {"ND_image_color4", "color4f", "ND_convert_color4_color3", "srgb_texture"},
        {"ND_image_float", "float", "ND_convert_float_color3", ""},
        {"ND_image_vector3", "float3", "ND_convert_vector3_color3", ""},
        {"ND_tiledimage_color3", "color3f", "", "srgb_texture"},
        {"ND_gltf_image_color3_color3_1_0", "color3f", "", "srgb_texture"},
    };
    return cases;
}

// A unit quad in the XY plane (st from 0 to 1) bound to /Looks/M, scaled by
// `scale` around the origin.
inline std::string QuadLayer(float scale)
{
    const std::string s = std::to_string(scale);
    return "def Mesh \"Quad\" (prepend apiSchemas = [\"MaterialBindingAPI\"])\n"
           "{\n"
           "    int[] faceVertexCounts = [4]\n"
           "    int[] faceVertexIndices = [0, 1, 2, 3]\n"
           "    point3f[] points = [(-" + s + ", -" + s + ", 0), (" + s + ", -" + s + ", 0), (" + s + ", " + s +
           ", 0), (-" + s + ", " + s + ", 0)]\n"
           "    texCoord2f[] primvars:st = [(0, 0), (1, 0), (1, 1), (0, 1)] (interpolation = \"vertex\")\n"
           "    uniform token subdivisionScheme = \"none\"\n"
           "    rel material:binding = </Looks/M>\n"
           "}\n";
}

// UsdPreviewSurface emitting the texture (no diffuse, no specular), so an
// image without lights shows the texture values.
inline std::string PreviewSurfaceStage(std::string const &file, std::string const &sourceColorSpace, float scale = 1)
{
    return "#usda 1.0\n" + QuadLayer(scale) +
           "def Scope \"Looks\"\n"
           "{\n"
           "    def Material \"M\"\n"
           "    {\n"
           "        token outputs:surface.connect = </Looks/M/Surface.outputs:surface>\n"
           "        def Shader \"Surface\"\n"
           "        {\n"
           "            uniform token info:id = \"UsdPreviewSurface\"\n"
           "            color3f inputs:diffuseColor = (0, 0, 0)\n"
           "            int inputs:useSpecularWorkflow = 1\n"
           "            color3f inputs:specularColor = (0, 0, 0)\n"
           "            color3f inputs:emissiveColor.connect = </Looks/M/Tex.outputs:rgb>\n"
           "            token outputs:surface\n"
           "        }\n"
           "        def Shader \"Primvar\"\n"
           "        {\n"
           "            uniform token info:id = \"UsdPrimvarReader_float2\"\n"
           "            string inputs:varname = \"st\"\n"
           "            float2 outputs:result\n"
           "        }\n"
           "        def Shader \"Tex\"\n"
           "        {\n"
           "            uniform token info:id = \"UsdUVTexture\"\n"
           "            asset inputs:file = @" + file + "@\n"
           "            token inputs:sourceColorSpace = \"" + sourceColorSpace + "\"\n"
           "            float2 inputs:st.connect = </Looks/M/Primvar.outputs:result>\n"
           "            float3 outputs:rgb\n"
           "        }\n"
           "    }\n"
           "}\n";
}

// A MaterialX network authored in USD: image node -> (adapter) -> emission.
inline std::string MtlxStage(MtlxImageCase const &c, std::string const &file, float scale = 1)
{
    std::string colorSpace = *c.colorSpace ? std::string(" (colorSpace = \"") + c.colorSpace + "\")" : "";
    std::string upstream = *c.adapter ? "</Looks/M/Adapter.outputs:out>" : "</Looks/M/Image.outputs:out>";
    std::string adapter;
    if (*c.adapter)
        adapter = std::string("        def Shader \"Adapter\"\n"
                              "        {\n"
                              "            uniform token info:id = \"") +
                  c.adapter +
                  "\"\n"
                  "            " +
                  c.output +
                  " inputs:in.connect = </Looks/M/Image.outputs:out>\n"
                  "            color3f outputs:out\n"
                  "        }\n";
    return "#usda 1.0\n" + QuadLayer(scale) +
           "def Scope \"Looks\"\n"
           "{\n"
           "    def Material \"M\"\n"
           "    {\n"
           "        token outputs:mtlx:surface.connect = </Looks/M/Surface.outputs:out>\n"
           "        def Shader \"Surface\"\n"
           "        {\n"
           "            uniform token info:id = \"ND_standard_surface_surfaceshader\"\n"
           "            float inputs:base = 0\n"
           "            float inputs:specular = 0\n"
           "            float inputs:emission = 1\n"
           "            color3f inputs:emission_color.connect = " + upstream + "\n"
           "            token outputs:out\n"
           "        }\n" + adapter +
           "        def Shader \"Image\"\n"
           "        {\n"
           "            uniform token info:id = \"" + c.id + "\"\n"
           "            asset inputs:file = @" + file + "@" + colorSpace + "\n"
           "            " + c.output + " outputs:out\n"
           "        }\n"
           "    }\n"
           "}\n";
}

// A MaterialX document with an emitting material reading `file`. `prefixScope`:
// "" no fileprefix, "document" fileprefix="textures/" on the document,
// "override" the same plus fileprefix="" on the image node.
inline std::string MtlxDocument(std::string const &file, std::string const &prefixScope)
{
    const bool prefix = prefixScope != "";
    const std::string override = prefixScope == "override" ? " fileprefix=\"\"" : "";
    return std::string("<?xml version=\"1.0\"?>\n<materialx version=\"1.39\"") +
           (prefix ? " fileprefix=\"textures/\"" : "") +
           ">\n"
           "  <image name=\"Image\" type=\"color3\"" + override + ">\n"
           "    <input name=\"file\" type=\"filename\" value=\"" + file + "\" colorspace=\"srgb_texture\" />\n"
           "  </image>\n"
           "  <standard_surface name=\"Surface\" type=\"surfaceshader\">\n"
           "    <input name=\"base\" type=\"float\" value=\"0\" />\n"
           "    <input name=\"specular\" type=\"float\" value=\"0\" />\n"
           "    <input name=\"emission\" type=\"float\" value=\"1\" />\n"
           "    <input name=\"emission_color\" type=\"color3\" nodename=\"Image\" />\n"
           "  </standard_surface>\n"
           "  <surfacematerial name=\"M\" type=\"material\">\n"
           "    <input name=\"surfaceshader\" type=\"surfaceshader\" nodename=\"Surface\" />\n"
           "  </surfacematerial>\n"
           "</materialx>\n";
}

// A stage referencing the materials of a .mtlx file and binding /MaterialX/Materials/M.
inline std::string MtlxReferenceStage(std::string const &mtlxFile, float scale = 1)
{
    std::string quad = QuadLayer(scale);
    const std::string from = "</Looks/M>";
    quad.replace(quad.find(from), from.size(), "</Mtlx/Materials/M>");
    return "#usda 1.0\n" + quad + "def \"Mtlx\" (references = @" + mtlxFile + "@</MaterialX>)\n{\n}\n";
}

} // namespace test
