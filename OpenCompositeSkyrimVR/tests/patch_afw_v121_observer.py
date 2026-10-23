"""Add the passive mask observer without normalizing XrHMD's original bytes."""
from pathlib import Path

path = Path(__file__).resolve().parents[1] / 'DrvOpenXR/XrHMD.cpp'
data = path.read_bytes()
include = b'#include <thread>\r\n'
assert data.count(include) == 1 and b'AFWSourceVisibilityObserver.h' not in data
data = data.replace(include, include + b'#include "AFWSourceVisibilityObserver.h"\r\n')
start = data.index(b'static XrFovf SourceCanvasFov(')
end = data.index(b'\r\nvoid XrHMD::GetRecommendedRenderTargetSize', start)
original = data[start:end]
assert b'\tstd::lock_guard<std::mutex> lock(mutex);' in original
body = '''static XrFovf SourceCanvasFov(const XrView views[2],unsigned eye)
{
    using namespace afw_source_canvas;
    std::array<afw_finished_eye::Fov,2> fovs{};
    std::array<std::array<double,16>,2> transforms{};
    State observed;bool fittedNow=false;XrFovf result{};
    {
        std::lock_guard<std::mutex> lock(mutex);
        if(!state.ready){
            if(!SourceCanvasViews(views,fovs,transforms))OOVR_ABORTF("AFW Canvas V103: invalid runtime view pair");
            State fitted;
            if(!Fit(state,fovs,transforms,fitted))OOVR_ABORTF("AFW Canvas V96: source frustum does not fit reserved allocation; test rejected");
            state=fitted;observed=state;fittedNow=true;
            for(unsigned i=0;i<2;++i){const auto& p=state.eyes[i];
                OOVR_LOGF("AFW Canvas V96: eye=%u source=%ux%u crop=%u,%u,%u,%u fov=%.9f,%.9f,%.9f,%.9f pixelRatio=%.6f nativeReference=1",i,p.width,p.height,
                    p.realLeft,p.realTop,p.realWidth,p.realHeight,p.render.left,p.render.right,p.render.up,p.render.down,p.pixelRatio);
            }
        }
        const auto& f=state.eyes[eye].render;
        result={float(atan(f.left)),float(atan(f.right)),float(atan(f.up)),float(atan(f.down))};
    }
    // The observer may take the XR call lock: never hold the canvas lock here.
    if(fittedNow)ObserveSourceVisibility(observed,fovs,transforms);
    return result;
}
'''.replace('\n', '\r\n').encode()
updated = data[:start] + body + data[end:]
assert updated[:start] == data[:start] and updated[start+len(body):] == data[end:]
path.write_bytes(updated)
print('Passive visibility audit added outside canvas lock; existing render/projection algorithms retained.')
