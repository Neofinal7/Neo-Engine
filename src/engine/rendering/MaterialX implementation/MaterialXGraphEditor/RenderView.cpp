//
// Copyright Contributors to the MaterialX Project
// SPDX-License-Identifier: Apache-2.0
//

#include <MaterialXGraphEditor/RenderView.h>

#include <MaterialXRender/StbImageLoader.h>

namespace mx = MaterialX;

RenderView::RenderView(mx::DocumentPtr doc,
                       mx::DocumentPtr stdLib,
                       const std::string&,
                       const std::string&,
                       const mx::FileSearchPath&,
                       int viewWidth,
                       int viewHeight) :
    _document(doc),
    _stdLib(stdLib),
    _genContext(mx::GlslShaderGenerator::create()),
    _viewCamera(mx::Camera::create()),
    _envCamera(mx::Camera::create()),
    _shadowCamera(mx::Camera::create()),
    _viewWidth(viewWidth),
    _viewHeight(viewHeight)
{
    _imageHandler = mx::ImageHandler::create(mx::StbImageLoader::create());
    _genContext.getOptions().shaderInterfaceType = mx::SHADER_INTERFACE_COMPLETE;
}

void RenderView::initialize()
{
}

void RenderView::setSpecularEnvironmentMethod(mx::HwSpecularEnvironmentMethod)
{
}

void RenderView::setEnvSampleCount(int)
{
}

void RenderView::setLightRotation(float)
{
}

void RenderView::setShadowMapEnable(bool)
{
}

void RenderView::setDocumentModifiers(const DocumentModifiers&)
{
}

std::vector<mx::MeshPartitionPtr> RenderView::getGeometryList()
{
    return _geometryList;
}

mx::FileSearchPath RenderView::getMaterialSearchPath()
{
    return mx::FileSearchPath();
}

void RenderView::setViewWidth(int width)
{
    _viewWidth = width;
}

int RenderView::getViewWidth() const
{
    return _viewWidth;
}

void RenderView::setViewHeight(int height)
{
    _viewHeight = height;
}

int RenderView::getViewHeight() const
{
    return _viewHeight;
}

float RenderView::getPixelRatio() const
{
    return _pixelRatio;
}

mx::ImageHandlerPtr RenderView::getImageHandler() const
{
    return _imageHandler;
}

mx::GlslMaterialPtr RenderView::getSelectedMaterial() const
{
    if (_selectedMaterial >= 0 && _selectedMaterial < static_cast<int>(_materials.size()))
    {
        return _materials[_selectedMaterial];
    }
    return nullptr;
}

mx::MeshPartitionPtr RenderView::getSelectedGeometry() const
{
    return _selectedGeom;
}

mx::GenContext& RenderView::getGenContext()
{
    return _genContext;
}

std::map<mx::MeshPartitionPtr, mx::GlslMaterialPtr> RenderView::getMaterialAssignments()
{
    return _materialAssignments;
}

std::vector<mx::GlslMaterialPtr> RenderView::getMaterials()
{
    return _materials;
}

mx::CameraPtr RenderView::getViewCamera()
{
    return _viewCamera;
}

const mx::StringSet& RenderView::getXincludeFiles() const
{
    return _xincludeFiles;
}

void RenderView::requestFrameCapture(const mx::FilePath&)
{
}

void RenderView::requestExit()
{
    _exitRequested = true;
}

float RenderView::getCameraZoom()
{
    return _cameraZoom;
}

void RenderView::setCameraZoom(float amount)
{
    _cameraZoom = amount;
}

bool RenderView::getMaterialCompilation()
{
    return _materialCompilation;
}

void RenderView::setMaterialCompilation(bool mat)
{
    _materialCompilation = mat;
}

void RenderView::setEmbeddedMode(bool embedded)
{
    _embeddedMode = embedded;
}

void RenderView::drawContents()
{
}

void RenderView::reloadShaders()
{
}

void RenderView::setDocument(mx::DocumentPtr document)
{
    _document = document;
}

void RenderView::assignMaterial(mx::MeshPartitionPtr geometry, mx::GlslMaterialPtr material)
{
    if (geometry)
    {
        _materialAssignments[geometry] = material;
    }
}

void RenderView::updateMaterials(mx::TypedElementPtr)
{
    _materialCompilation = false;
}

void RenderView::setMouseButtonEvent(int, bool, mx::Vector2)
{
}

void RenderView::setMouseMotionEvent(mx::Vector2)
{
}

void RenderView::setKeyEvent(int)
{
}

void RenderView::setScrollEvent(float)
{
}

void RenderView::setMaterial(mx::TypedElementPtr)
{
}

void RenderView::loadMesh(const mx::FilePath&)
{
}

unsigned int RenderView::getFrame() const
{
    return _frame;
}

void RenderView::setFrame(unsigned int frame)
{
    _frame = frame;
}
