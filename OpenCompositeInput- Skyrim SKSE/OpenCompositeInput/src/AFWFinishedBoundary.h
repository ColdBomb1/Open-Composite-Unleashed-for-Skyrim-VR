#pragma once
#include <cstdint>
#include <string_view>

namespace afw_compact_trial {
// The final UI copy is an engine method boundary, not a delay or draw count.
// Its return may publish the pair once. Subsequent work is observed until the
// native frame ends, so a later writer cannot silently invalidate the boundary.
class FinishedBoundary {
    bool enabled_=false,finished_=false,closed_=true,failed_=false;
    uint32_t frame_=0,control_=0,commands_=0,operations_=0,writes_=0;
public:
    bool Begin(bool enabled,uint32_t frame){
        if(!closed_)return false;
        enabled_=enabled;frame_=frame;control_=0;finished_=failed_=false;closed_=!enabled;commands_=operations_=writes_=0;return true;
    }
    bool Ready(uint32_t frame,std::string_view stage,bool before,unsigned uiPasses)const{
        return enabled_&&!closed_&&!finished_&&!failed_&&frame==frame_&&!before&&uiPasses&&stage=="ISCopyDynamicFetchDisabled";
    }
    bool Finish(uint32_t frame,std::string_view stage,bool before,unsigned uiPasses,uint32_t control=0){
        if(!Ready(frame,stage,before,uiPasses))return false;
        control_=control;finished_=true;return true;
    }
    bool Tail(bool write,bool operation){
        if(!finished_||closed_)return false;
        (operation?operations_:commands_)++;if(write){++writes_;failed_=true;}return !failed_;
    }
    bool Close(){if(closed_||!finished_)return false;closed_=true;return !failed_;}
    void Reset(){enabled_=finished_=failed_=false;closed_=true;frame_=control_=commands_=operations_=writes_=0;}
    bool Finished()const{return finished_;}
    bool Closed()const{return closed_;}
    uint32_t Frame()const{return frame_;}
    uint32_t Control()const{return control_;}
    uint32_t Commands()const{return commands_;}
    uint32_t Operations()const{return operations_;}
    uint32_t Writes()const{return writes_;}
};
}
