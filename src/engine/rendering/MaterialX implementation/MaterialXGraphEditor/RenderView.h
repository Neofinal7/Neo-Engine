//
// Copyright Contributors to the MaterialX Project
// SPDX-License-Identifier: Apache-2.0
//

#ifndef MATERIALX_RENDERVIEW_H
#define MATERIALX_RENDERVIEW_H

#include <MaterialXGenGlsl/GlslShaderGenerator.h>
#include <MaterialXRender/Camera.h>
#include <MaterialXRender/ImageHandler.h>
#include <MaterialXRenderGlsl/GlslMaterial.h>

#include <filesystem>
#include <map>
#include <memory>
#include <vector>

namespace mx = MaterialX;

class RenderView;
using RenderViewPtr = std::shared_ptr<RenderView>;

class DocumentModifiers
{
  public:
    mx::StringMap remapElements;
    mx::StringSet skipElements;
    std::string filePrefixTerminator;
};

class RenderView
{
  public:
    RenderView(mx::DocumentPtr doc,
               mx::DocumentPtr stdLib,
               const std::string& meshFilename,
               const std::string& envRadianceFilename,
               const mx::FileSearchPath& searchPath,
               int viewWidth,
               int viewHeight);
    ~RenderView() = default;

    void initialize();
    void setSpecularEnvironmentMethod(mx::HwSpecularEnvironmentMethod method);
    void setEnvSampleCount(int count);
    void setLightRotation(float rotation);
    void setShadowMapEnable(bool enable);
    void setDocumentModifiers(const DocumentModifiers& modifiers);

    std::vector<mx::MeshPartitionPtr> getGeometryList();
    mx::FileSearchPath getMaterialSearchPath();

    void setViewWidth(int width);
    int getViewWidth() const;
    void setViewHeight(int height);
    int getViewHeight() const;
    float getPixelRatio() const;

    mx::ImageHandlerPtr getImageHandler() const;
    mx::GlslMaterialPtr getSelectedMaterial() const;
    mx::MeshPartitionPtr getSelectedGeometry() const;
    mx::GenContext& getGenContext();
    std::map<mx::MeshPartitionPtr, mx::GlslMaterialPtr> getMaterialAssignments();
    std::vector<mx::GlslMaterialPtr> getMaterials();
    mx::CameraPtr getViewCamera();
    const mx::StringSet& getXincludeFiles() const;

    void requestFrameCapture(const mx::FilePath& filename);
    void requestExit();
    float getCameraZoom();
    void setCameraZoom(float amount);
    bool getMaterialCompilation();
    void setMaterialCompilation(bool mat);
    void setEmbeddedMode(bool embedded);

    void drawContents();
    unsigned int _textureID = 0;
    void reloadShaders();

    void setDocument(mx::DocumentPtr document);
    void assignMaterial(mx::MeshPartitionPtr geometry, mx::GlslMaterialPtr material);
    void updateMaterials(mx::TypedElementPtr typedElem);
    void setMouseButtonEvent(int button, bool down, mx::Vector2 pos);
    void setMouseMotionEvent(mx::Vector2 pos);
    void setKeyEvent(int key);
    void setScrollEvent(float scrollY);
    void setMaterial(mx::TypedElementPtr elem);

    void loadMesh(const mx::FilePath& filename);

    unsigned int getFrame() const;
    void setFrame(unsigned int frame);

  private:
    mx::DocumentPtr _document{};
    mx::DocumentPtr _stdLib{};
    mx::ImageHandlerPtr _imageHandler{};
    mx::GenContext _genContext;
    mx::CameraPtr _viewCamera{};
    mx::CameraPtr _envCamera{};
    mx::CameraPtr _shadowCamera{};
    mx::StringSet _xincludeFiles{};
    std::vector<mx::GlslMaterialPtr> _materials{};
    std::map<mx::MeshPartitionPtr, mx::GlslMaterialPtr> _materialAssignments{};
    std::vector<mx::MeshPartitionPtr> _geometryList{};
    mx::MeshPartitionPtr _selectedGeom{};
    int _selectedMaterial = 0;
    int _viewWidth = 0;
    int _viewHeight = 0;
    float _pixelRatio = 1.0f;
    float _cameraZoom = 1.0f;
    bool _materialCompilation = false;
    bool _captureRequested = false;
    bool _exitRequested = false;
    unsigned int _frame = 0;
    bool _embeddedMode = false;
};

#endif
