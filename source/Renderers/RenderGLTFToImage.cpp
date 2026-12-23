////////////////////////////////////////////////////////////////////////////////////
// Copyright 2023-2024 Nathan C. Crews IV
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice, this
//    list of conditions and the following disclaimer.
//
// 2. Redistributions in binary form must reproduce the above copyright notice,
//    this list of conditions and the following disclaimer in the documentation
//    and/or other materials provided with the distribution.
//
// 3. Neither the name of the copyright holder nor the names of its
//    contributors may be used to endorse or promote products derived from
//    this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
// DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
// FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
// DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
// SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
// CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
// OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
////////////////////////////////////////////////////////////////////////////////////


#include "Renderers/RenderGLTFToImage.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>

#ifndef NCRAFT_ENABLE_GLB_TEXTURE_EXTRACTOR
#define NCRAFT_ENABLE_GLB_TEXTURE_EXTRACTOR 1
#endif

#if NCRAFT_ENABLE_GLB_TEXTURE_EXTRACTOR
#include "GLBTextureExtractor.h"
#endif

namespace NCrewsImageGen
{
namespace
{
std::string GetLowerFileExtension(const std::filesystem::path& filePath)
{
    std::string fileExt = filePath.extension().string();
    std::transform(fileExt.begin(), fileExt.end(), fileExt.begin(), ::tolower);
    return fileExt;
}
bool BuildSingleMeshModelFromTriangleMesh(const std::filesystem::path& filePath,
                                          geometry::TriangleMesh&& mesh,
                                          visualization::rendering::TriangleMeshModel& outModel)
{
    if (mesh.IsEmpty() || !mesh.HasTriangles())
    {
        return false;
    }

    if (!mesh.HasTriangleNormals())
    {
        mesh.ComputeTriangleNormals();
    }
    if (!mesh.HasVertexNormals())
    {
        mesh.ComputeVertexNormals();
    }

    outModel.meshes_.clear();
    outModel.materials_.clear();

    visualization::rendering::TriangleMeshModel::MeshInfo meshInfo;
    meshInfo.mesh = std::make_shared<geometry::TriangleMesh>(std::move(mesh));
    meshInfo.mesh_name = filePath.filename().u8string();
    meshInfo.material_idx = 0;
    outModel.meshes_.push_back(meshInfo);

    visualization::rendering::MaterialRecord defaultMaterial;
    defaultMaterial.name = "default_material";
    defaultMaterial.shader = "defaultLit";
    defaultMaterial.base_color = Eigen::Vector4f(0.72f, 0.72f, 0.72f, 1.0f);
    defaultMaterial.base_metallic = 0.0f;
    defaultMaterial.base_roughness = 0.85f;
    outModel.materials_.push_back(defaultMaterial);

    return true;
}

bool HasRenderableGeometry(const visualization::rendering::TriangleMeshModel& model)
{
    for (const auto& meshInfo : model.meshes_)
    {
        if (meshInfo.mesh && !meshInfo.mesh->IsEmpty() && meshInfo.mesh->HasTriangles())
        {
            return true;
        }
    }

    return false;
}

// Moves the model to the origin and gives it a fixed size. Clipping planes, shadows and
// ambient occlusion work in world units, so very large or very small models rendered blank.
void NormalizeModel(visualization::rendering::TriangleMeshModel& model)
{
    constexpr double kTargetExtent = 10.0;
    geometry::AxisAlignedBoundingBox bounds;
    for (const auto& meshInfo : model.meshes_)
    {
        if (meshInfo.mesh && !meshInfo.mesh->IsEmpty())
        {
            bounds += meshInfo.mesh->GetAxisAlignedBoundingBox();
        }
    }

    const double extent = bounds.GetMaxExtent();
    if (!std::isfinite(extent) || (extent <= 0.0))
    {
        return;
    }

    const Eigen::Vector3d center = bounds.GetCenter();
    const double scale = kTargetExtent / extent;
    for (auto& meshInfo : model.meshes_)
    {
        if (meshInfo.mesh)
        {
            for (auto& vertex : meshInfo.mesh->vertices_)
            {
                vertex = (vertex - center) * scale;
            }
        }
    }
}

// Places the camera along viewDirection, just far enough for the whole bounding box to fit.
void FrameCamera(Open3DScene& scene, const Eigen::Vector3d& viewDirection, int width, int height)
{
    constexpr double kVerticalFov = 45.0;
    constexpr double kMargin = 1.06;
    const auto& bounds = scene.GetBoundingBox();
    const Eigen::Vector3d center = bounds.GetCenter();
    const double aspect = double(width) / double(height);
    const double tanY = std::tan(kVerticalFov * 3.14159265358979323846 / 360.0) / kMargin;
    const double tanX = tanY * aspect;

    const Eigen::Vector3d toEye = viewDirection.normalized();
    const Eigen::Vector3d right = Eigen::Vector3d(0, 1, 0).cross(toEye).normalized();
    const Eigen::Vector3d up = toEye.cross(right);

    double distance = 0.0;
    for (const Eigen::Vector3d& corner : bounds.GetBoxPoints())
    {
        const Eigen::Vector3d offset = corner - center;
        const double needed = std::max(std::abs(offset.dot(right)) / tanX, std::abs(offset.dot(up)) / tanY);
        distance = std::max(distance, needed + offset.dot(toEye));
    }

    const double radius = 0.5 * bounds.GetExtent().norm();
    const double nearPlane = std::max(distance - (1.1 * radius), distance * 0.01);
    const double farPlane = distance + (4.0 * radius);
    scene.GetCamera()->SetProjection(kVerticalFov, aspect, nearPlane, farPlane,
                                     visualization::rendering::Camera::FovType::Vertical);

    const Eigen::Vector3d eye = center + (toEye * distance);
    scene.GetCamera()->LookAt(center.cast<float>(), eye.cast<float>(), Eigen::Vector3f(0, 1, 0));
}

std::size_t CountAlbedoImages(const visualization::rendering::TriangleMeshModel& model)
{
    return std::count_if(model.materials_.begin(), model.materials_.end(),
        [](const auto& material) { return material.albedo_img && material.albedo_img->HasData(); });
}

// Returns the texture paths written in an FBX file, as stored there (UTF-8).
std::set<std::string> ReadTextureReferences(const std::string& data)
{
    std::set<std::string> references;
    std::string lower = data;
    std::transform(lower.begin(), lower.end(), lower.begin(),
        [](char ch) { return ((ch >= 'A') && (ch <= 'Z')) ? char(ch + 32) : ch; });

    for (const char* extension : { ".png", ".jpg", ".jpeg" })
    {
        const std::size_t extensionLength = std::strlen(extension);
        for (std::size_t end = lower.find(extension); end != std::string::npos; end = lower.find(extension, end + 1))
        {
            std::size_t start = end;
            while ((start > 0) && (end - start < 1024) && (static_cast<unsigned char>(data[start - 1]) >= 32) &&
                   !std::strchr("\"<>|*?", data[start - 1]))
            {
                --start;
            }
            if (start < end)
            {
                references.insert(data.substr(start, end - start + extensionLength));
            }
        }
    }
    return references;
}

// Returns the rest of each line that starts with one of the keywords (OBJ and MTL files).
std::vector<std::string> ReadStatements(const std::string& data, const std::string& keywordPrefix)
{
    std::vector<std::string> values;
    std::istringstream lines(data);
    for (std::string line; std::getline(lines, line);)
    {
        const std::size_t start = line.find_first_not_of(" \t");
        if ((start == std::string::npos) || (line.compare(start, keywordPrefix.size(), keywordPrefix) != 0))
        {
            continue;
        }
        const std::size_t value = line.find_first_not_of(" \t", line.find_first_of(" \t", start));
        const std::size_t last = line.find_last_not_of(" \t\r");
        if ((value != std::string::npos) && (value <= last))
        {
            values.push_back(line.substr(value, last - value + 1));
        }
    }
    return values;
}

std::string ReadWholeFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

// Looks for a file name in the folders around the model: its subfolders, then the parent
// and grandparent folders with their direct subfolders.
std::filesystem::path FindNearby(const std::filesystem::path& modelFolder, const std::filesystem::path& fileName)
{
    constexpr int kMaxFoldersPerLevel = 64;
    std::error_code error;
    std::filesystem::path folder = modelFolder;
    for (int level = 0; level < 3; ++level)
    {
        if (std::filesystem::is_regular_file(folder / fileName, error))
        {
            return folder / fileName;
        }
        int visited = 0;
        for (std::filesystem::directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, error), last;
             !error && (it != last) && (visited < kMaxFoldersPerLevel); it.increment(error))
        {
            std::error_code entryError;
            if (it->is_directory(entryError))
            {
                ++visited;
                if (std::filesystem::is_regular_file(it->path() / fileName, entryError))
                {
                    return it->path() / fileName;
                }
            }
        }
        if (!folder.has_parent_path() || (folder.parent_path() == folder))
        {
            break;
        }
        folder = folder.parent_path();
    }
    return {};
}

// Open3D finds a texture only at the exact place the model names, and cannot open images in
// folders with non-ASCII names. Copy the model and its textures, which asset packs often
// keep in a neighbouring folder, to a temp folder and load them from there.
void FindNearbyTextures(const std::filesystem::path& filePath, visualization::rendering::TriangleMeshModel& model)
{
    constexpr std::uintmax_t kMaxFileBytes = 128ULL * 1024ULL * 1024ULL;
    namespace fs = std::filesystem;
    const std::size_t found = CountAlbedoImages(model);
    std::error_code error;
    if ((found == model.materials_.size()) || (fs::file_size(filePath, error) > kMaxFileBytes) || error)
    {
        return;
    }

    static volatile LONG s_stageCounter = 0;
    const fs::path stage = fs::temp_directory_path() / (L"ncmodel_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetTickCount64()) + L"_" + std::to_wstring(InterlockedIncrement(&s_stageCounter)));
    try
    {
        const std::string data = ReadWholeFile(filePath);

        // Deep enough for references such as ..\\..\\Textures\\x.png to stay inside the stage
        const fs::path modelFolder = stage / "a" / "b" / "c" / "d";
        fs::create_directories(modelFolder);
        std::set<std::string> references;
        if (GetLowerFileExtension(filePath) == ".obj")
        {
            for (const std::string& library : ReadStatements(data, "mtllib"))
            {
                const fs::path name = fs::u8path(library).filename();
                const fs::path source = filePath.parent_path() / name;
                if (!fs::is_regular_file(source, error) || (fs::file_size(source, error) > kMaxFileBytes))
                {
                    continue;
                }
                fs::copy_file(source, modelFolder / name, fs::copy_options::skip_existing, error);
                for (std::string texture : ReadStatements(ReadWholeFile(source), "map_"))
                {
                    if (texture[0] == '-') // options such as "-s 1 1 1" come before the file name
                    {
                        texture = texture.substr(texture.find_last_of(" \t") + 1);
                    }
                    references.insert(texture);
                }
            }
        }
        else
        {
            references = ReadTextureReferences(data);
        }

        bool copied = false;
        for (const std::string& reference : references)
        {
            const fs::path stored = fs::u8path(reference);
            const fs::path source = FindNearby(filePath.parent_path(), stored.filename());
            if (source.empty() || (fs::file_size(source, error) > kMaxFileBytes) || error)
            {
                continue;
            }

            std::vector<fs::path> targets{ modelFolder / stored.filename() };
            if (stored.is_relative() && !stored.has_root_path())
            {
                const fs::path target = (modelFolder / stored).lexically_normal();
                const fs::path inside = target.lexically_relative(stage);
                if (!inside.empty() && (*inside.begin() != ".."))
                {
                    targets.push_back(target);
                }
            }
            for (const fs::path& target : targets)
            {
                fs::create_directories(target.parent_path());
                fs::copy_file(source, target, fs::copy_options::skip_existing, error);
                copied = copied || !error;
            }
        }

        if (copied)
        {
            const fs::path stagedModel = modelFolder / (L"model" + filePath.extension().wstring());
            fs::copy_file(filePath, stagedModel);
            visualization::rendering::TriangleMeshModel reloaded;
            if (io::ReadTriangleModel(stagedModel.u8string(), reloaded, {}) && (CountAlbedoImages(reloaded) > found))
            {
                model = std::move(reloaded);
            }
        }
    }
    catch (const std::exception& e)
    {
        utility::LogInfo("FindNearbyTextures: {}", e.what());
    }
    fs::remove_all(stage, error);
}

bool LoadModelForRender(const std::filesystem::path& filePath,
                        visualization::rendering::TriangleMeshModel& outModel,
                        bool logTextureDebug = false)
{
    std::string fileExt = GetLowerFileExtension(filePath);
    utility::LogInfo("LoadModelForRender: begin file={} extension={}", filePath.u8string().c_str(), fileExt.c_str());

    if (fileExt == ".stl")
    {
        geometry::TriangleMesh stlMesh;
        io::ReadTriangleMeshOptions meshOptions;
        meshOptions.enable_post_processing = true;

        bool meshSuccess = io::ReadTriangleMesh(filePath.u8string(), stlMesh, meshOptions);
        if (!meshSuccess)
        {
            utility::LogInfo("LoadModelForRender: STL read failed for {}", filePath.u8string().c_str());
            return false;
        }
        const bool builtStlModel = BuildSingleMeshModelFromTriangleMesh(filePath, std::move(stlMesh), outModel);
        if (!builtStlModel)
        {
            utility::LogInfo("LoadModelForRender: STL mesh conversion failed for {}", filePath.u8string().c_str());
            return false;
        }

        utility::LogInfo("LoadModelForRender: STL read/conversion succeeded for {}", filePath.u8string().c_str());
        return true;
    }

    io::ReadTriangleModelOptions modelOptions;
    bool modelSuccess = io::ReadTriangleModel(filePath.u8string(), outModel, modelOptions);
    if (modelSuccess)
    {
        utility::LogInfo("LoadModelForRender: ReadTriangleModel succeeded for {} (meshes={}, materials={})",
            filePath.u8string().c_str(),
            outModel.meshes_.size(),
            outModel.materials_.size());
    }

    if (!modelSuccess || !HasRenderableGeometry(outModel))
    {
        utility::LogInfo("ReadTriangleModel failed or returned no renderable geometry for {}, trying ReadTriangleMesh fallback...",
                         filePath.u8string().c_str());

        geometry::TriangleMesh fallbackMesh;
        io::ReadTriangleMeshOptions fallbackOptions;
        fallbackOptions.enable_post_processing = true;

        bool fallbackSuccess = io::ReadTriangleMesh(filePath.u8string(), fallbackMesh, fallbackOptions);
        if (fallbackSuccess &&
            BuildSingleMeshModelFromTriangleMesh(filePath, std::move(fallbackMesh), outModel))
        {
            utility::LogInfo("ReadTriangleMesh fallback succeeded for {}", filePath.u8string().c_str());
            utility::LogInfo("LoadModelForRender: fallback produced model for {} (meshes={}, materials={})",
                filePath.u8string().c_str(),
                outModel.meshes_.size(),
                outModel.materials_.size());
            return true;
        }

        utility::LogInfo("ReadTriangleMesh fallback failed for {}", filePath.u8string().c_str());
        return false;
    }

    if ((fileExt == ".fbx") || (fileExt == ".obj"))
    {
        FindNearbyTextures(filePath, outModel);
    }

    if (fileExt == ".glb")
    {
        bool hasMissingTextures = false;
        std::size_t missingTextureMaterialCount = 0;
        for (const auto& mat : outModel.materials_)
        {
            if (!mat.albedo_img)
            {
                hasMissingTextures = true;
                ++missingTextureMaterialCount;
            }
        }

        if (hasMissingTextures)
        {
            utility::LogInfo("LoadModelForRender: GLB has missing albedo textures (materials_missing={}) for {}",
                missingTextureMaterialCount,
                filePath.u8string().c_str());
#if NCRAFT_ENABLE_GLB_TEXTURE_EXTRACTOR
            if (logTextureDebug)
            {
                utility::LogInfo("[TEXTURE DEBUG] Attempting to extract WebP textures...");
            }
            GLBTextureExtractor::ExtractTextures(filePath.u8string(), outModel);
#endif
        }
    }
    utility::LogInfo("LoadModelForRender: completed successfully for {} (extension={})",
        filePath.u8string().c_str(),
        fileExt.c_str());

    return true;
}
}

UINT RenderModelsToImages(std::filesystem::path& appPath, std::vector<std::filesystem::path>& filePaths,
                          NCrewsImageGen::AppSettings& imageSettings,
                          tbb::concurrent_vector<NCrewsImageGen::FileProcessPackage>& outRenderResults)
{
    open3d::utility::Logger::GetInstance().SetVerbosityLevel(utility::VerbosityLevel::Error);
    open3d::utility::Logger::GetInstance().SetPrintFunction(nullptr);

    const int width = imageSettings.imageWidth;
    const int height = imageSettings.imageHeight;

    std::filesystem::path resourcePath = appPath;
    resourcePath += L"resources";
    EngineInstance::SetResourcePath(resourcePath.string().c_str());

    std::vector<std::filesystem::path> batchModeFilenames;

    for (std::filesystem::path testPath : filePaths)
    {
        if (std::filesystem::is_directory(testPath))
        {
            GetFileNamesFromDirectory(testPath, ModelFileExtensions, batchModeFilenames);
        }
        else
        {
            for (std::string fext : ModelFileExtensions)
            {
                if (!testPath.extension().compare(fext))
                {
                    batchModeFilenames.push_back(testPath);
                    break;
                }
            }
        }
    }

    if (batchModeFilenames.empty())
    {
        return 0;
    }

    if (batchModeFilenames.size() > 25)
    {
        int retval = MessageBox(nullptr, L"    Proceed to Generate Images?", L"Info: Many files selected", MB_YESNO);

        if (retval != 6)
        {
            return 0;
        }
    }

    utility::LogInfo("processing {} files....", batchModeFilenames.size());

    for (std::filesystem::path reqPath : batchModeFilenames)
    {
        const std::string reqFileExt = GetLowerFileExtension(reqPath);
        utility::LogInfo("RenderModelsToImages: render attempt queued file={} extension={}",
                         reqPath.u8string().c_str(),
                         reqFileExt.c_str());
        utility::LogInfo("Checking image cache for {}", reqPath.u8string().c_str());

        NCrewsImageGen::FileProcessPackage toAddResult(reqPath);

        uintmax_t fsize = 0;
        __std_win_error wep = std::filesystem::_File_size(reqPath, fsize);

        toAddResult.m_imageFileCacheOk = false;
        toAddResult.m_fileSize = fsize;
        toAddResult.m_modelType = 1;

        std::filesystem::file_time_type sourceFiletime = std::filesystem::last_write_time(reqPath);
        std::filesystem::path imagePath = reqPath;
        // "_preview" keeps a texture that has the same name as the model from being overwritten
        imagePath.replace_filename(reqPath.stem().wstring() + L"_preview");
        imagePath += std::filesystem::path(imageSettings.imageFormat.empty() || (imageSettings.imageFormat[0] == '.')
            ? imageSettings.imageFormat : "." + imageSettings.imageFormat);

        toAddResult.m_ImageName = imagePath;

        if (std::filesystem::exists(imagePath))
        {
            std::filesystem::file_time_type imageFiletime = std::filesystem::last_write_time(imagePath);

            if (sourceFiletime <= imageFiletime)
            {
                utility::LogInfo("Skipping image, file up to date: {} (extension={})",
                                 imagePath.u8string().c_str(),
                                 reqFileExt.c_str());
                toAddResult.m_imageFileCacheOk = true;
            }
        }

        outRenderResults.push_back(toAddResult);
    }

    utility::Timer timer;
    double exeTime = 0.0, execExecTotal = 0.0;

    try
    {
        FilamentRenderer* renderer =
            new FilamentRenderer(EngineInstance::GetInstance(), width, height,
                                 EngineInstance::GetResourceManager());

        if (!renderer)
        {
            return 0;
        }

        for (int sz = 0; sz < outRenderResults.size(); ++sz)
        {
            if (outRenderResults[sz].m_imageFileCacheOk == false)
            {
                const std::string renderFileExt = GetLowerFileExtension(outRenderResults[sz].m_FileName);
                utility::LogInfo("RenderModelsToImages: rendering file={} extension={}",
                                 outRenderResults[sz].m_FileName.u8string().c_str(),
                                 renderFileExt.c_str());
                timer.Start();
                UINT renderStatus = RenderModelToImage(renderer, imageSettings, outRenderResults[sz]);
                timer.Stop();

                exeTime = timer.GetDurationInSecond();
                execExecTotal += exeTime;

                outRenderResults[sz].m_processTimeSeconds = exeTime;

                if (renderStatus == 0)
                {
                    utility::LogInfo("Render failed for {}", outRenderResults[sz].m_FileName.u8string().c_str());
                    try
                    {
                        if (std::filesystem::exists(outRenderResults[sz].m_ImageName))
                        {
                            uintmax_t outputSize = std::filesystem::file_size(outRenderResults[sz].m_ImageName);
                            if (outputSize == 0)
                            {
                                std::filesystem::remove(outRenderResults[sz].m_ImageName);
                            }
                        }
                    }
                    catch (...)
                    {
                        utility::LogInfo("Failed to inspect/cleanup output image {}", outRenderResults[sz].m_ImageName.u8string().c_str());
                    }
                }
                else
                {
                    utility::LogInfo("Render succeeded for {}", outRenderResults[sz].m_FileName.u8string().c_str());
                }
            }
            utility::LogInfo("Load/Render process duration for {}, {}s", outRenderResults[sz].m_FileName.u8string(), exeTime);
        }

        utility::LogInfo("Finished rendering {} files, Total Process Duration: {} seconds", outRenderResults.size(), execExecTotal);

        delete renderer;
    }
    catch (...)
    {
        utility::LogInfo("Load/Render process crashed..");
    }

    return 1;
}


UINT RenderModelToImage(FilamentRenderer* modelRenderer,
                        NCrewsImageGen::AppSettings& imageSettings, NCrewsImageGen::FileProcessPackage& fileInfo)
{
    const int width = imageSettings.imageWidth;
    const int height = imageSettings.imageHeight;
    bool model_success = false;
    bool image_written = false;
    visualization::rendering::TriangleMeshModel loaded_model;
    const std::string fileExt = GetLowerFileExtension(fileInfo.m_FileName);
    utility::LogInfo("RenderModelToImage: begin file={} extension={}", fileInfo.m_FileName.u8string().c_str(), fileExt.c_str());

    try
    {
        model_success = LoadModelForRender(fileInfo.m_FileName, loaded_model, false);
    }
    catch (...)
    {
        model_success = false;
        utility::LogInfo("RenderModelToImage: exception while loading model {}", fileInfo.m_FileName.u8string().c_str());
        return 0;
    }

    if (!model_success)
    {
        utility::LogInfo("RenderModelToImage: model load failed for {} (extension={})", fileInfo.m_FileName.u8string().c_str(), fileExt.c_str());
        return 0;
    }

    if (model_success)
    {
        std::unique_ptr<Open3DScene> scene(new Open3DScene(*modelRenderer));

        if (scene)
        {
            NormalizeModel(loaded_model);
            scene->AddModel(fileInfo.m_FileName.u8string(), loaded_model);

            // Lighting: soften and brighten slightly (IBL + sun)
            scene->SetLighting(Open3DScene::LightingProfile::SOFT_SHADOWS,
                               Eigen::Vector3f(0.577f, -0.577f, -0.577f));
            // Fine-tune intensities
            scene->GetScene()->SetIndirectLightIntensity(36000.0f);
            scene->GetScene()->SetSunLightIntensity(70000.0f);
            scene->GetView()->SetAmbientOcclusion(true, true);
            scene->GetView()->SetAntiAliasing(true, true);

            scene->ShowAxes(false);

            auto& bounds = scene->GetBoundingBox();

            if (bounds.GetMaxExtent() > 0.0f)
            {
                FrameCamera(*scene, Eigen::Vector3d(1.0 / 1.5, 1.0, 1.0), width, height);

                std::shared_ptr<geometry::Image> img;
                auto callback = [&img](std::shared_ptr<geometry::Image> _img)
                    {
                        img = _img;
                    };

                scene->GetView()->SetViewport(0, 0, width, height);

                modelRenderer->RenderToImage(scene->GetView(), scene->GetScene(), callback);
                modelRenderer->BeginFrame();
                modelRenderer->EndFrame();

                if (img && img->HasData()) {
                    if (!io::WriteImage(fileInfo.m_ImageName.u8string(), *img))
                    {
                        utility::LogInfo("Failed writing output image {}", fileInfo.m_ImageName.u8string().c_str());
                        return 0;
                    }
                    image_written = true;
                } else {
                    utility::LogWarning("RenderModelToImage: RenderToImage produced null/empty image for {} (extension={})",
                        fileInfo.m_FileName.u8string().c_str(),
                        fileExt.c_str());
                    return 0;
                }
            }
            else
            {
                utility::LogInfo("Skipping render for {} because bounding box extent is zero",
                                 fileInfo.m_FileName.u8string().c_str());
                return 0;
            }
        }
        else
        {
            utility::LogInfo("RenderModelToImage: failed to create Open3D scene for {}", fileInfo.m_FileName.u8string().c_str());
            return 0;
        }
    }

    utility::LogInfo("RenderModelToImage: completed for {} (status={})",
        fileInfo.m_FileName.u8string().c_str(),
        image_written ? "success" : "failed");
    return image_written ? 1U : 0U;
}

HBITMAP RenderModelToHBITMAP(std::filesystem::path& appPath,
                             NCrewsImageGen::AppSettings& imageSettings, std::filesystem::path& filePath)
{
    HBITMAP result = NULL;
    const int width = 1024;
    const int height = 768;
    bool model_success = false;
    visualization::rendering::TriangleMeshModel loaded_model;
    std::filesystem::path imagePath = filePath;
    const std::string fileExt = GetLowerFileExtension(filePath);
    utility::LogInfo("RenderModelToHBITMAP: begin file={} extension={}", filePath.u8string().c_str(), fileExt.c_str());

    std::filesystem::path resourcePath = appPath;
    resourcePath += "resources";

    // Compile-time switch for debug logging (default OFF)
#ifndef NCRAFT_ENABLE_TEXTURE_DEBUG
#define NCRAFT_ENABLE_TEXTURE_DEBUG 0
#endif
#if NCRAFT_ENABLE_TEXTURE_DEBUG
    // Enable debug logging for texture loading to a file (use system temp directory)
    namespace fs = std::filesystem;
    const auto logPathFs = fs::temp_directory_path() / "Open3D_GLB_Debug.log";
    const std::string logPath = logPathFs.string();
    open3d::utility::SetVerbosityLevel(open3d::utility::VerbosityLevel::Debug);
    
    // Set log output to file
    if (FILE* logFile = fopen(logPath.c_str(), "a"))
    {
        fclose(logFile);
        utility::Logger::GetInstance().SetPrintFunction(
            [logPath](const std::string& msg) {
                if (FILE* f = fopen(logPath.c_str(), "a")) {
                    fprintf(f, "%s\n", msg.c_str());
                    fflush(f);
                    fclose(f);
                }
            });
    }
#else
    // Silence Open3D logs for production builds
    open3d::utility::SetVerbosityLevel(open3d::utility::VerbosityLevel::Error);
#endif
    
    EngineInstance::SetResourcePath(resourcePath.string().c_str());

    std::unique_ptr<FilamentRenderer> renderer(
        new FilamentRenderer(EngineInstance::GetInstance(), width, height,
                             EngineInstance::GetResourceManager()));

    if (!renderer)
    {
        utility::LogInfo("RenderModelToHBITMAP: renderer allocation failed for {} (extension={})",
                         filePath.u8string().c_str(),
                         fileExt.c_str());
        return 0;
    }

    // Always a new file in the temp folder: next to the model it could replace a texture
    static volatile LONG s_imageCounter = 0;
    imagePath = std::filesystem::temp_directory_path() /
        (L"ncthumb_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()) + L"_" +
         std::to_wstring(InterlockedIncrement(&s_imageCounter)) + L".png");

    utility::LogInfo("[TEXTURE DEBUG] Loading model from: {}", filePath.u8string());
    
    try
    {
        model_success = LoadModelForRender(filePath, loaded_model, true);
        
        if (model_success)
        {
            utility::LogInfo("RenderModelToHBITMAP: model load succeeded for {} (extension={})",
                             filePath.u8string().c_str(),
                             fileExt.c_str());
            utility::LogInfo("[TEXTURE DEBUG] Model loaded successfully");
            utility::LogInfo("[TEXTURE DEBUG] Number of meshes: {}", loaded_model.meshes_.size());
            utility::LogInfo("[TEXTURE DEBUG] Number of materials: {}", loaded_model.materials_.size());
            
            // Log material details after extraction attempt
            for (size_t i = 0; i < loaded_model.materials_.size(); ++i)
            {
                auto& mat = loaded_model.materials_[i];
                utility::LogInfo("[TEXTURE DEBUG] Material {}: name='{}'", i, mat.name);
                utility::LogInfo("[TEXTURE DEBUG]   - Has albedo map: {}", mat.albedo_img ? "YES" : "NO");
                utility::LogInfo("[TEXTURE DEBUG]   - Has normal map: {}", mat.normal_img ? "YES" : "NO");
                utility::LogInfo("[TEXTURE DEBUG]   - Has roughness map: {}", mat.roughness_img ? "YES" : "NO");
                utility::LogInfo("[TEXTURE DEBUG]   - Has metallic map: {}", mat.metallic_img ? "YES" : "NO");
                if (mat.albedo_img)
                {
                    utility::LogInfo("[TEXTURE DEBUG]   - Albedo map size: {}x{}", 
                                     mat.albedo_img->width_, mat.albedo_img->height_);
                }
            }
        }
        else
        {
            utility::LogInfo("RenderModelToHBITMAP: model load failed for {} (extension={})",
                             filePath.u8string().c_str(),
                             fileExt.c_str());
            utility::LogInfo("[TEXTURE DEBUG] Model loading FAILED");
        }
    }
    catch (const std::exception& e)
    {
        utility::LogInfo("[TEXTURE DEBUG] Exception loading model: {}", e.what());
        model_success = false;
        return 0;
    }
    catch (...)
    {
        utility::LogInfo("[TEXTURE DEBUG] Unknown exception loading model");
        model_success = false;
        return 0;
    }

    if (model_success)
    {
        auto* scene = new Open3DScene(*renderer);

        if (scene)
        {
            utility::LogInfo("[TEXTURE DEBUG] Adding model to scene...");
            NormalizeModel(loaded_model);
            scene->AddModel(filePath.u8string(), loaded_model);

            // Lighting tweaks to better match glTF viewer
            scene->SetLighting(Open3DScene::LightingProfile::SOFT_SHADOWS,
                               Eigen::Vector3f(0.577f, -0.577f, -0.577f));
            scene->GetScene()->SetIndirectLightIntensity(36000.0f);
            scene->GetScene()->SetSunLightIntensity(70000.0f);
            scene->GetView()->SetAmbientOcclusion(true, true);
            scene->GetView()->SetAntiAliasing(true, true);

            scene->ShowAxes(false);

            auto& bounds = scene->GetBoundingBox();

            if (bounds.GetMaxExtent() > 0.0f)
            {
                FrameCamera(*scene, Eigen::Vector3d(0.8, 1.0, 1.0), width, height);

                std::shared_ptr<geometry::Image> img;
                auto callback = [&img](std::shared_ptr<geometry::Image> _img)
                    {
                        img = _img;
                    };

                scene->GetView()->SetViewport(0, 0, width, height);

                renderer->RenderToImage(scene->GetView(), scene->GetScene(), callback);
                renderer->BeginFrame();
                renderer->EndFrame();

                if (img && img->HasData()) {
                    if (!io::WriteImage(imagePath.u8string(), *img))
                    {
                        utility::LogInfo("Thumbnail: failed writing temp image file {}", imagePath.u8string().c_str());
                        return 0;
                    }
                } else {
                    utility::LogWarning("[TEXTURE DEBUG] RenderToImage produced null/empty image");
                    return 0;
                }

                utility::LogInfo("Thumbnail: writing temp image file {}", imagePath.u8string().c_str());

                Gdiplus::Bitmap* bitmap = Gdiplus::Bitmap::FromFile(imagePath.c_str(), 0);
                if (bitmap)
                {
                    Gdiplus::Status status = bitmap->GetHBITMAP(NULL, &result);
                    if (result)
                    {
                        utility::LogInfo("got HBITMAP ok");
                    }
                    delete bitmap;
                }

                // Best-effort cleanup of temp image file
                try { std::filesystem::remove(imagePath); } catch (...) {}
            }
            else
            {
                utility::LogInfo("Thumbnail: skipping render for {} because bounding box extent is zero",
                                 filePath.u8string().c_str());
                return 0;
            }
        }

        delete scene;
    }

    utility::LogInfo("RenderModelToHBITMAP: completed file={} extension={} status={}",
                     filePath.u8string().c_str(),
                     fileExt.c_str(),
                     result ? "success" : "failed");
    return result;
}


int GetEncoderClsid(const WCHAR* format, CLSID* pClsid)
{
    UINT  num = 0;          // number of image encoders
    UINT  size = 0;         // size of the image encoder array in bytes

    ImageCodecInfo* pImageCodecInfo = NULL;

    GetImageEncodersSize(&num, &size);
    if (size == 0)
        return -1;  // Failure

    pImageCodecInfo = (ImageCodecInfo*)(malloc(size));
    if (pImageCodecInfo == NULL)
        return -1;  // Failure

    GetImageEncoders(num, size, pImageCodecInfo);

    for (UINT j = 0; j < num; ++j)
    {
        if (wcscmp(pImageCodecInfo[j].MimeType, format) == 0)
        {
            *pClsid = pImageCodecInfo[j].Clsid;
            free(pImageCodecInfo);
            return j;  // Success
        }
    }

    free(pImageCodecInfo);
    return -1;  // Failure
}


}