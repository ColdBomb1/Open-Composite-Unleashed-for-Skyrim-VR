#pragma once
#include <chrono>
#include <array>
#include <vector>
#include <algorithm>
#include <sstream>
#include <cstdint>
#include <cmath>

namespace afw_probe {
// Automatic performance trial. No user timing/capture button required. A-B-A
// measurements finish BEFORE costly binding observation/depth readback begins.
// Baseline includes the same installed hook fast paths, but no stereo-depth
// classifier queries or extra-eye depth draw work. Not a GPU timing API.
class DepthTrial {
public:
    using Clock=std::chrono::steady_clock;
    enum Phase { Waiting, Warmup, Baseline, StereoDepth, Recovery, Diagnostics, Finished, Aborted };
    static const char* Name(Phase p) {
        static const char* names[]{"waiting","warmup","baseline","stereo_depth","recovery_baseline","diagnostics","finished","aborted"};
        return names[p];
    }
    Phase phase=Waiting;
    // Follow-up boundary-only capture does not repeat the established A-B-A
    // trial or issue timestamp queries. Fixed warmup and diagnostic timeouts.
    void BoundaryOnly(bool value) { if(phase==Waiting) boundaryOnly_=value; }
    // Visible AFW hands trial: 8 s baseline, 120 s candidate, 8 s recovery.
    // No large oracle readbacks or user-timed events in this mode.
    void VisibleHands(bool value) { if(phase==Waiting) visibleHands_=value; }
    bool Retain() const { return phase==StereoDepth || phase==Diagnostics; }
    bool Observe() const { return phase==Diagnostics; }
    unsigned Frames() const { return frames_; }
    std::string Report() const { return report_.str(); }
    void GpuSample(uint64_t serial,uint64_t beginTick,uint64_t nowTick,double ms) {
        if(serial==lastGpuSerial_ || !serial) return;
        lastGpuSerial_=serial;
        if(frames_<8 || (phase!=Baseline && phase!=StereoDepth && phase!=Recovery) ||
            beginTick<phaseTick_ || beginTick>nowTick || nowTick-beginTick>1000 || !std::isfinite(ms) || ms<=0 || ms>=200) return;
        if(gpu_.size()<8192) gpu_.push_back(ms);
    }
    void SetPhaseTick(uint64_t tick) { phaseTick_=tick; }
    void Abort(const char* reason) {
        if(phase==Finished || phase==Aborted) return;
        report_<<"abort_reason="<<reason<<'\n'; phase=Aborted;
    }
    void Tick(uint32_t seq,bool gameplay,uint64_t identity,uint64_t issued,uint64_t rejected,uint64_t missing,
        Clock::time_point now=Clock::now()) {
        if(phase==Finished || phase==Aborted) return;
        if(!gameplay || !identity) {
            if(phase!=Waiting && phase!=Warmup) Abort("gameplay_interrupted");
            else { phase=Waiting; previous_=false; }
            return;
        }
        if(phase==Waiting) {
            start_=now; last_=now; identity_=identity; sequence_=seq; previous_=false;
            phase=Warmup; report_<<"trial_version=3\nboundary_only="<<boundaryOnly_<<"\nintervals_are_cpu_observed_control_cadence_not_gpu_ms=1\n";
        }
        if(identity!=identity_) { Abort("main_depth_changed"); return; }
        if(previous_ && seq==sequence_) return;
        const auto seconds=std::chrono::duration<double>(now-start_).count();
        const Phase next=visibleHands_ ? (seconds<10?Warmup:seconds<18?Baseline:seconds<138?StereoDepth:seconds<146?Recovery:Finished) :
            boundaryOnly_ ? (seconds<10?Warmup:seconds<26?Diagnostics:Finished) :
            (seconds<10?Warmup:seconds<18?Baseline:seconds<26?StereoDepth:seconds<34?Recovery:seconds<50?Diagnostics:Finished);
        if(next!=phase) {
            Summarize(issued,rejected,missing);
            phase=next; frames_=0; intervals_.clear(); gpu_.clear(); counters_={issued,rejected,missing};
            if(next==Finished) {
                report_<<"depth_execution_observed="<<depthExecuted_
                    <<"\ngpu_cost_comparison_available="<<(depthExecuted_ && measuredPhases_==3)
                    <<"\nvisibility_certified=0\n";
                if(!depthExecuted_) report_<<"invalid_reason=no_stereo_depth_draws_issued\n";
                if(boundaryOnly_) report_<<"gpu_measurement=not_requested_boundary_only\n";
                else if(measuredPhases_!=3) report_<<"invalid_reason=insufficient_gpu_samples\n";
            }
        } else if(previous_ && frames_>=8 && (phase==Baseline || phase==StereoDepth || phase==Recovery)) {
            if(intervals_.size()<8192) intervals_.push_back(std::chrono::duration<double,std::milli>(now-last_).count());
        }
        sequence_=seq; last_=now; previous_=true; ++frames_;
    }
private:
    void Summarize(uint64_t issued,uint64_t rejected,uint64_t missing) {
        if(phase==StereoDepth || (boundaryOnly_ && phase==Diagnostics)) depthExecuted_=issued>counters_[0];
        if((phase==Baseline || phase==StereoDepth || phase==Recovery) && gpu_.size()>=16) ++measuredPhases_;
        report_<<"phase="<<Name(phase)<<" frames="<<frames_<<" measured_intervals="<<intervals_.size()
            <<" issued="<<issued-counters_[0]<<" rejected="<<rejected-counters_[1]<<" missing_clear="<<missing-counters_[2];
        if(!intervals_.empty()) {
            std::sort(intervals_.begin(),intervals_.end()); double sum=0; for(auto v:intervals_) sum+=v;
            report_<<" mean_ms="<<sum/intervals_.size()<<" median_ms="<<intervals_[intervals_.size()/2]
                <<" p95_ms="<<intervals_[(intervals_.size()-1)*95/100];
        }
        report_<<" gpu_samples="<<gpu_.size();
        if(!gpu_.empty()) {
            std::sort(gpu_.begin(),gpu_.end()); double sum=0; for(auto v:gpu_) sum+=v;
            report_<<" gpu_elapsed_mean_ms="<<sum/gpu_.size()<<" gpu_elapsed_median_ms="<<gpu_[gpu_.size()/2]
                <<" gpu_elapsed_p95_ms="<<gpu_[(gpu_.size()-1)*95/100];
        }
        report_<<'\n';
    }
    Clock::time_point start_{},last_{};
    uint64_t identity_=0;
    uint32_t sequence_=0;
    unsigned frames_=0;
    bool previous_=false;
    bool boundaryOnly_=false;
    bool visibleHands_=false;
    bool depthExecuted_=false;
    unsigned measuredPhases_=0;
    std::array<uint64_t,3> counters_{};
    uint64_t phaseTick_=0,lastGpuSerial_=0;
    std::vector<double> intervals_,gpu_;
    std::ostringstream report_;
};
inline DepthTrial depthTrial;
} // namespace afw_probe
