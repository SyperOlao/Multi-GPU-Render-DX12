//
// Created by SyperOlao on 17.12.2026.
//

#include "VoxelWorld.h"
#include <stdexcept>

namespace Voxels {
    VoxelWorld::VoxelWorld(ChunkCoord first, ChunkCoord last) {
        Resize(first, last);
    }

    VoxelWorld::VoxelWorld(const VoxelWorld& source, ChunkWindow region)
        : worldId_(source.worldId_), first_(region.first), last_(region.last) {
        for (int x=first_.x;x<=last_.x;++x) for (int y=first_.y;y<=last_.y;++y)
            for (int z=first_.z;z<=last_.z;++z) {
                const ChunkCoord c{x,y,z};
                auto& state=chunks_.emplace_hint(chunks_.end(),c,source.chunks_.at(c))->second;
                state.dirty=false;
                state.generated.reset(); // Weather needs only the CPU snapshot.
                if (const auto it=source.levels_.find(c);it!=source.levels_.end())
                    levels_.emplace_hint(levels_.end(),*it);
            }
    }

    void VoxelWorld::KeepSideBorders(bool enabled) {
        keepSides_=enabled;
        if (enabled || borders_.empty()) return;
        for (const auto& [c,blocks] : borders_) MarkNeighbors(c);
        borders_.clear();
    }

    std::vector<ChunkCoord> VoxelWorld::Resize(ChunkCoord first, ChunkCoord last) {
        if (first.x > last.x || first.y > last.y || first.z > last.z)
            throw std::invalid_argument("Invalid chunk range");

        const auto previous=Bounds();
        const bool populated=!chunks_.empty();
        blockedPrefix_ = 0;
        first_ = first;
        last_ = last;
        const auto side = [&](ChunkCoord c) {
            if (!keepSides_ || c.y<first.y || c.y>last.y) return false;
            return ((c.x==first.x-1 || c.x==last.x+1) && c.z>=first.z && c.z<=last.z) ||
                   ((c.z==first.z-1 || c.z==last.z+1) && c.x>=first.x && c.x<=last.x);
        };
        for (auto it=borders_.begin();it!=borders_.end();) {
            if (!side(it->first) && !Bounds().Contains(it->first)) it=borders_.erase(it);
            else ++it;
        }
        for (auto it = chunks_.begin(); it != chunks_.end();) {
            const auto c = it->first;
            if (!Bounds().Contains(c)) {
                levels_.erase(c);
                falls_.erase(c);
                wetBlocks_.erase(c);
                // Rebuilding a whole receding strip just to expose the back
                // wall wastes uploads and opens a seam during its fade-out.
                if (side(c) && !it->second.loading)
                    borders_.emplace(c,std::move(it->second.blocks));
                else if (!it->second.blocks.Empty()) MarkNeighbors(c);
                it = chunks_.erase(it);
            } else {
                ++it;
            }
        }
        // Remove queued work for evicted chunks before a coordinate can be reused.
        dirty_.erase(std::remove_if(dirty_.begin(), dirty_.end(),
            [&](ChunkCoord c) { return !Bounds().Contains(c); }), dirty_.end());
        std::vector<ChunkCoord> added;
        for (int x = first.x; x <= last.x; ++x)
            for (int y = first.y; y <= last.y; ++y)
                for (int z = first.z; z <= last.z; ++z) {
                    const ChunkCoord c{x, y, z};
                    if (populated && previous.Contains(c)) continue;
                    auto [it, inserted] = chunks_.try_emplace(c);
                    if (!inserted) continue;
                    it->second.generation = ++generation_;
                    if (auto old=borders_.extract(c); !old.empty())
                        it->second.blocks=std::move(old.mapped());
                    MarkDirty(c);
                    added.push_back(c);
                }
        return added;
    }

    void VoxelWorld::MarkNeighbors(ChunkCoord c) {
        MarkDirty({c.x-1,c.y,c.z});
        MarkDirty({c.x+1,c.y,c.z});
        MarkDirty({c.x,c.y-1,c.z});
        MarkDirty({c.x,c.y+1,c.z});
        MarkDirty({c.x,c.y,c.z-1});
        MarkDirty({c.x,c.y,c.z+1});
    }

    void VoxelWorld::Replace(ChunkCoord c, VoxelChunk blocks, std::shared_ptr<const GpuBlocks> generated) {
        auto& state = chunks_.at(c);
        state.generated = std::move(generated);
        auto& current = state.blocks;
        levels_.erase(c);
        if (current == blocks) return;
        wetBlocks_.erase(c);
        current = std::move(blocks);
        MarkDirty(c);
        MarkNeighbors(c);
    }

    std::uint64_t VoxelWorld::Revision(ChunkCoord c) const {
        const auto it = chunks_.find(c);
        return it == chunks_.end() ? 0 : it->second.revision;
    }

    ChunkTicket VoxelWorld::Version(ChunkCoord c) const {
        const auto it = chunks_.find(c);
        if (it == chunks_.end()) return {c, worldId_, 0, 0};
        return {c, worldId_, it->second.generation, it->second.revision};
    }

    void VoxelWorld::BeginWorld() {
        borders_.clear();
        levels_.clear();
        falls_.clear();
        wetBlocks_.clear();
        blockedPrefix_ = 0;
        ++worldId_;
        for (auto& [c,state] : chunks_) {
            state.loading = state.refreshing = false;
            MarkDirty(c);
        }
    }

    void VoxelWorld::PrioritizeEdit(Cell p) {
        blockedPrefix_ = 0;
        const auto [c, local] = Locate(p);
        const auto promote = [&](ChunkCoord selected) {
            const auto it = std::find(dirty_.begin(), dirty_.end(), selected);
            if (it != dirty_.end()) std::rotate(dirty_.begin(), it, it+1);
        };
        constexpr int edge = VoxelChunk::Size-1;
        if (!local.x || local.x == edge) promote({c.x+(local.x ? 1 : -1), c.y, c.z});
        if (!local.y || local.y == edge) promote({c.x, c.y+(local.y ? 1 : -1), c.z});
        if (!local.z || local.z == edge) promote({c.x, c.y, c.z+(local.z ? 1 : -1)});
        promote(c);
    }

    Cell VoxelWorld::MinCell() const {
        return FirstCell(first_);
    }

    Cell VoxelWorld::EndCell() const {
        return FirstCell({last_.x + 1, last_.y + 1, last_.z + 1});
    }

    const VoxelChunk *VoxelWorld::Find(ChunkCoord c) const {
        const auto it = chunks_.find(c);
        return it == chunks_.end() ? nullptr : &it->second.blocks;
    }

    BlockType VoxelWorld::BaseBlock(const Cell global) const {
        const auto [c, p] = Locate(global);
        const auto *chunk = Find(c);
        return chunk ? chunk->GetBlock(p.x, p.y, p.z) : BlockType::Air;
    }

    int VoxelWorld::FallLevel(Cell global) const {
        if (falls_.empty()) return 0;
        const auto [c,p]=Locate(global);
        const auto chunk=falls_.find(c);
        if (chunk==falls_.end()) return 0;
        const auto level=chunk->second.find(CellIndex(p));
        return level==chunk->second.end() ? 0 : level->second;
    }

    BlockType VoxelWorld::GetBlock(Cell global) const {
        const auto type=BaseBlock(global);
        return type==BlockType::Air && FallLevel(global) ? BlockType::Water : type;
    }

    void VoxelWorld::UpdateWaterfalls(WaterLevels patches, std::vector<Cell>* changed) {
        for (auto& [c,next] : patches) {
            if (!Bounds().Contains(c)) continue;
            auto& current=falls_[c];
            // Both maps are ordered. Emit a changed height once and keep the
            // combined palette when only the surface shape has changed.
            auto a=current.begin(), b=next.begin();
            bool occupancy=false;
            while (a!=current.end() || b!=next.end()) {
                int index;
                if (b==next.end() || (a!=current.end() && a->first<b->first)) {
                    index=(a++)->first;
                    occupancy=true;
                } else if (a==current.end() || b->first<a->first) {
                    index=(b++)->first;
                    occupancy=true;
                } else {
                    index=a->first;
                    const bool same=a->second==b->second;
                    ++a;
                    ++b;
                    if (same) continue;
                }
                if (changed) changed->push_back(GlobalCell(c,index));
            }
            if (occupancy) wetBlocks_.erase(c);
            if (next.empty()) falls_.erase(c);
            else current=std::move(next);
        }
    }

    const VoxelChunk* VoxelWorld::WaterBlocks(ChunkCoord c) const {
        const auto* base=Find(c);
        const auto it=falls_.find(c);
        if (!base || it==falls_.end()) return base;
        auto [wet,inserted]=wetBlocks_.try_emplace(c,*base);
        if (inserted) for (const auto& [index,level] : it->second) {
            const auto p=GlobalCell({},index);
            if (base->GetBlock(p.x,p.y,p.z)==BlockType::Air)
                wet->second.SetBlock(p.x,p.y,p.z,BlockType::Water);
        }
        return &wet->second;
    }

    void VoxelWorld::MarkDirty(const ChunkCoord c, bool lodOnly) {
        const auto it = chunks_.find(c);
        if (it == chunks_.end()) return;
        // A dirty neighbor also invalidates any running snapshot of this chunk.
        it->second.revision = ++revision_;
        if (!it->second.dirty || !lodOnly) it->second.lodOnly=lodOnly;
        if (it->second.dirty) return;

        dirty_.push_back(c);
        it->second.dirty = true;
        // Coalesced changes share the first enqueue time until this revision is scheduled.
        using Clock = std::chrono::steady_clock;
        it->second.dirtySince = trackDirtyTime_ ? Clock::now() : Clock::time_point{};
    }

    int VoxelWorld::WaterLevel(Cell global) const {
        const auto type=BaseBlock(global);
        if (type==BlockType::Air) return FallLevel(global);
        if (type!=BlockType::Water) return 0;
        const auto [c, p] = Locate(global);
        const auto chunk = levels_.find(c);
        if (chunk == levels_.end()) return FullWater;
        const auto level = chunk->second.find(CellIndex(p));
        return level == chunk->second.end() ? FullWater : level->second;
    }

    unsigned VoxelWorld::WaterDrop(Cell corner) const {
        int total = 0, count = 0;
        for (int dx : {-1,0}) for (int dz : {-1,0}) {
            const Cell p{corner.x+dx,corner.y,corner.z+dz};
            const int level = WaterLevel(p);
            if (!level) continue;
            if (GetBlock({p.x,p.y+1,p.z})==BlockType::Water) return 0;
            total += FullWater-level;
            ++count;
        }
        return count ? (128*total)/(FullWater*count) : 0;
    }

    double VoxelWorld::WaterHeight(Cell p, double u, double v) const {
        if (levels_.empty() && falls_.empty()) return 1.;
        // Same two triangles and shared diagonal as ExpandQuad.
        const double a = WaterDrop(p), b = WaterDrop({p.x+1,p.y,p.z+1});
        const double side = u>v ? WaterDrop({p.x+1,p.y,p.z}) : WaterDrop({p.x,p.y,p.z+1});
        const double lo = std::min(u,v), hi = std::max(u,v);
        return 1.-(a*(1.-hi) + side*(hi-lo) + b*lo)/128.;
    }

    bool VoxelWorld::SetBlock(Cell global, BlockType type, int level) {
        return WriteBlock(global,type,level,false);
    }

    bool VoxelWorld::SetFlow(Cell global, int level) {
        return WriteBlock(global,level ? BlockType::Water : BlockType::Air,level,true);
    }

    bool VoxelWorld::WriteBlock(Cell global, BlockType type, int level, bool flow) {
        const auto [c, p] = Locate(global);
        const auto it = chunks_.find(c);
        if (it == chunks_.end()) {
            return false;
        }

        auto &blocks = it->second.blocks;
        const auto previous = blocks.GetBlock(p.x, p.y, p.z);
        if (flow && previous!=BlockType::Water && previous!=BlockType::Air) return false;
        if (type == BlockType::Water && (level < 1 || level > FullWater)) return false;
        if (type == previous) {
            if (type != BlockType::Water || WaterLevel(global) == level) return false;
        } else if (!blocks.SetBlock(p.x, p.y, p.z, type)) return false;

        // An immutable GPU snapshot cannot represent subsequent local writes.
        if (type != previous) {
            it->second.generated.reset();
            wetBlocks_.erase(c);
        }
        if (type == BlockType::Water && level < FullWater) {
            levels_[c][CellIndex(p)] = static_cast<std::uint8_t>(level);
        } else if (previous == BlockType::Water) {
            const auto chunk = levels_.find(c);
            if (chunk != levels_.end()) {
                chunk->second.erase(CellIndex(p));
                if (chunk->second.empty()) levels_.erase(chunk);
            }
        }
        // A newly wet or drained coarse cell can also change the shape of its solids.
        if (flow && type!=previous && it->second.lod.level) MarkDirty(c);
        // Both meshers only consume occupancy. Heights are applied at publication.
        if (type == previous || flow) return true;

        MarkDirty(c);
        // Only a change of surface class can change a neighbor's face.
        if (Definition(previous).surface == Definition(type).surface)
            return true;

        constexpr int edge = VoxelChunk::Size - 1;
        if (p.x == 0) MarkDirty({c.x - 1, c.y, c.z});
        if (p.x == edge) MarkDirty({c.x + 1, c.y, c.z});
        if (p.y == 0) MarkDirty({c.x, c.y - 1, c.z});
        if (p.y == edge) MarkDirty({c.x, c.y + 1, c.z});
        if (p.z == 0) MarkDirty({c.x, c.y, c.z - 1});
        if (p.z == edge) MarkDirty({c.x, c.y, c.z + 1});
        return true;
    }

    void VoxelWorld::SelectLods(ChunkCoord camera, int maxLevel, int minY, int maxY) {
        lodCounts_={};
        for (auto& [c,state] : chunks_) {
            auto& lod=state.lod;
            const int next=ChunkLod::Select(c,camera,lod.level,maxLevel);
            const int y=FirstCell(c).y;
            const int first=std::max(0,minY-y), end=std::min(VoxelChunk::Size,maxY+1-y);
            if ((next!=lod.level || (next && (first!=lod.firstY || end!=lod.endY))) &&
                !ChunkLod::Invariant(state.blocks)) MarkDirty(c,true);
            ++lodCounts_[next];
            lod.level=next;
            lod.firstY=first;
            lod.endY=end;
        }
    }

    void VoxelWorld::SetDetailMask(ChunkCoord c, std::uint64_t mask) {
        auto& lod=chunks_.at(c).lod;
        if (lod.level && lod.detailed!=mask) MarkDirty(c);
        lod.detailed=mask;
    }

    ChunkNeighbors VoxelWorld::MeshNeighbors(ChunkCoord c, VoxelChunk& scratch, bool includeFalls) const {
        const auto n=Neighbors(c,includeFalls);
        const auto& lod=chunks_.at(c).lod;
        if (!lod.level || ChunkLod::Invariant(n.center)) return n;
        scratch=lod.Reduce(n.center);
        return {scratch,n.minusX,n.plusX,n.minusY,n.plusY,n.minusZ,n.plusZ};
    }

    ChunkNeighbors VoxelWorld::Neighbors(const ChunkCoord c, bool includeFalls) const {
        const auto blocks = [&](ChunkCoord q) { return includeFalls ? WaterBlocks(q) : Find(q); };
        ChunkNeighbors result{includeFalls ? *WaterBlocks(c) : chunks_.at(c).blocks};
        const auto side = [&](ChunkCoord q) -> const VoxelChunk* {
            if (const auto* inside=blocks(q)) return inside;
            const auto it=borders_.find(q);
            return it==borders_.end() ? nullptr : &it->second;
        };
        result.minusX = side({c.x - 1, c.y, c.z});
        result.plusX = side({c.x + 1, c.y, c.z});
        result.minusY = blocks({c.x, c.y - 1, c.z});
        result.plusY = blocks({c.x, c.y + 1, c.z});
        result.minusZ = side({c.x, c.y, c.z - 1});
        result.plusZ = side({c.x, c.y, c.z + 1});
        return result;
    }

    void VoxelWorld::MarkAllDirty() {
        for (const auto &pair: chunks_) {
            MarkDirty(pair.first);
        }
    }

    bool VoxelWorld::CanMesh(ChunkCoord c) const {
        // A missing neighbor is a display edge. An incoming neighbor has unknown faces.
        const auto ready = [&](ChunkCoord p) {
            const auto it = chunks_.find(p);
            return it == chunks_.end() || !it->second.loading;
        };
        return ready(c) && ready({c.x-1,c.y,c.z}) && ready({c.x+1,c.y,c.z}) &&
               ready({c.x,c.y-1,c.z}) && ready({c.x,c.y+1,c.z}) &&
               ready({c.x,c.y,c.z-1}) && ready({c.x,c.y,c.z+1});
    }

    void VoxelWorld::MarkMeshQueued(const ChunkCoord c) {
        const auto next = NextDirty();
        if (!next || !(*next == c))
            throw std::logic_error("Expected the first dirty chunk");

        chunks_.at(c).dirty = false;
        dirty_.erase(dirty_.begin() + blockedPrefix_);
    }
    std::optional<ChunkCoord> VoxelWorld::NextDirty() const {
        while (blockedPrefix_ < dirty_.size()) {
            const auto c = dirty_[blockedPrefix_];
            if (CanMesh(c)) return c;
            ++blockedPrefix_;
        }
        return std::nullopt;
    }

}
