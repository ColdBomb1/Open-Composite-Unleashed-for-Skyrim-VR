#pragma once
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePipelineContract.h"

namespace afw_finished_pipeline {
// Submit reserves the upcoming physical eye. Never infer it from an instance
// ID or the preceding frame. Depth and world must consume one player frame.
class Frame {
    bool active_=false,world_=false,sealed_=false;
public:
    ReceiptV1 receipt;
    bool Begin(uint32_t sequence,uint32_t eye){
        if(active_||eye>1)return false;
        receipt={};receipt.sequence=sequence;receipt.eye=eye;
        active_=true;world_=sealed_=false;return true;
    }
    bool Depth(uint32_t sequence,uint32_t eye){
        if(!active_||sealed_||world_||sequence!=receipt.sequence||eye!=receipt.eye||receipt.depthCalls++){Fail();return false;}
        return true;
    }
    bool World(uint32_t sequence,uint32_t eye){
        if(!active_||sealed_||world_||sequence!=receipt.sequence||eye!=receipt.eye||receipt.depthCalls!=1){Fail();return false;}
        ++receipt.worldCalls;world_=true;return true;
    }
    bool Matches(uint32_t sequence,uint32_t eye)const{
        return active_&&!sealed_&&!receipt.failures&&sequence==receipt.sequence&&eye==receipt.eye;
    }
    bool Active()const{return active_;}
    bool Sealed()const{return sealed_;}
    void Fail(){++receipt.failures;receipt.complete=0;}
    // Expected menu/loading withdrawal discards a restored, unsubmitted frame.
    // It cannot conceal a real failure or revoke already submitted color.
    bool Withdraw(){
        if(sealed_||receipt.failures)return false;
        active_=world_=sealed_=false;receipt={};return true;
    }
    // Submit may be called inside the native player-view invocation. Seal only
    // after the audited stages and all their leases have ended. Keep the parent
    // lifetime active: it still owns the frame and rejects nested/repeated work.
    bool SealForSubmit(uint32_t sequence,uint32_t eye,bool restored){
        if(sequence!=receipt.sequence||eye!=receipt.eye||receipt.failures)return false;
        if(!active_)return Completed(sequence,eye)&&restored;
        if(receipt.depthCalls!=1||receipt.worldCalls!=1)return false;
        if(!restored){Fail();return false;}
        sealed_=true;receipt.restored=receipt.complete=1;return true;
    }
    void End(bool restored){
        if(!active_)return;
        if(sealed_&&!restored)Fail();
        receipt.restored=restored;
        receipt.complete=restored&&!receipt.failures&&receipt.depthCalls==1&&receipt.worldCalls==1;
        active_=world_=sealed_=false;
    }
    bool Completed(uint32_t sequence,uint32_t eye)const{
        return (!active_||sealed_)&&receipt.complete&&receipt.restored&&!receipt.failures&&receipt.sequence==sequence&&receipt.eye==eye;
    }
};
}
