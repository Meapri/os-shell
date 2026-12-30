#pragma once

#include "Model.h"
#include "Widgets.h"
#include <memory>

// Builds the page of a section. It must not outlive the model.
std::shared_ptr<Page> makePage(Section section, Model &model);
