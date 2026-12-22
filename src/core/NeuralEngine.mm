#include "core/LocalModelCatalog.h"

#import <CoreML/CoreML.h>

namespace speecher {

bool hasNeuralEngine()
{
    static const bool has = [] {
        for (id<MLComputeDeviceProtocol> device in MLModel.availableComputeDevices) {
            if ([device isKindOfClass:MLNeuralEngineComputeDevice.class]) {
                return true;
            }
        }
        return false;
    }();
    return has;
}

} // namespace speecher
