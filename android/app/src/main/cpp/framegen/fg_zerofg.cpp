#include "algorithm.h"

namespace zerofg {

std::unique_ptr<AlgorithmContext> CreateRc7Context(const CreateInfo &, Status *status)
{
    if (status)
        *status = Status::kUnsupported;
    return nullptr;
}

}
