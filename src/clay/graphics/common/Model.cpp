// class
#include "clay/graphics/common/Model.h"

namespace clay {

// (Loading a model from a file is Resources::loadModel: it has to register the meshes.)

// move constructor
Model::Model(Model&& other) noexcept {
    mModelGroups_ = std::move(other.mModelGroups_);
}

// move assignment
Model& Model::operator=(Model&& other) noexcept {
    if (this != &other) {
        mModelGroups_ = std::move(other.mModelGroups_);
    }
    return *this;
}

Model::~Model() {}

void Model::addElement(const ModelElement& element) {
    mModelGroups_.push_back(element);
}

void Model::setElementMaterial(size_t index, Handle<Material> material) {
    mModelGroups_.at(index).materialHandle = material;
}

} // namespace clay