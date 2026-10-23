// Appended after tiled-repair.hlsl by the offline replay. Build a compact GPU
// work queue so empty source regions do not launch any projection workgroups.
AppendStructuredBuffer<uint> repairQueueOut : register(u4);
StructuredBuffer<uint> repairQueue : register(t11);
[numthreads(64,1,1)]
void CSBuildRepairQueue(uint3 tid:SV_DispatchThreadID){
    uint columns=((uint)resolution.x+7)/8,rows=((uint)resolution.y+15)/16;
    if(tid.x>=columns*rows)return;
    uint2 group=uint2(tid.x%columns,tid.x/columns);
    if(SourceGroupNeedsRepair(group))repairQueueOut.Append(tid.x);
}
[numthreads(8,16,1)]
void CSQueuedDepth(uint3 group:SV_GroupID,uint3 thread:SV_GroupThreadID){
    uint columns=((uint)resolution.x+7)/8,index=repairQueue[group.x];
    uint2 sourceGroup=uint2(index%columns,index/columns);
    OriginalDepth(uint3(sourceGroup*uint2(8,16)+thread.xy,0));
}
