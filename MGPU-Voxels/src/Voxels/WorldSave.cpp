#include "WorldSave.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <system_error>

namespace Voxels {
    namespace fs = std::filesystem;
    namespace {
        using Changes = TerrainStream::Changes;
        constexpr unsigned SnowFormat = 3;
        constexpr std::size_t MaxBytes = 64*1024*1024, MaxChanges = 1024*1024;
        constexpr int N = VoxelChunk::Size;

        void Require(bool ok, const char* message) {
            if (!ok) throw std::runtime_error(message);
        }

        // CRC-32 covers the entire payload including its version and ID.
        std::uint32_t Checksum(std::string_view bytes) {
            std::uint32_t crc=0xffffffffu;
            for (unsigned char ch : bytes) {
                crc ^= ch;
                for (int bit=0;bit<8;++bit)
                    crc = (crc>>1) ^ ((crc&1) ? 0xedb88320u : 0u);
            }
            return ~crc;
        }

        // The on-disk format has no struct padding, STL objects or palette slots.
        // All scalar fields are 32-bit little-endian words, including IEEE floats.
        struct Writer {
            std::string data;
            void Word(std::uint32_t value) {
                for (unsigned i=0;i<32;i+=8) data.push_back(static_cast<char>(value>>i));
            }
            void Float(float value) {
                std::uint32_t bits;
                static_assert(sizeof(value)==sizeof(bits));
                std::memcpy(&bits,&value,sizeof(bits));
                Word(bits);
            }
            void Text(const std::string& value) {
                Word(static_cast<unsigned>(value.size()));
                data+=value;
            }
        };

        struct Reader {
            std::string_view bytes;
            unsigned Word() {
                Require(bytes.size()>=4,"Truncated save.");
                unsigned value=0;
                for (unsigned i=0;i<4;++i)
                    value|=unsigned(static_cast<unsigned char>(bytes[i]))<<(8*i);
                bytes.remove_prefix(4);
                return value;
            }
            int Int() { return static_cast<std::int32_t>(Word()); }
            bool Flag() {
                const auto n=Word();
                Require(n<=1,"Invalid save flag.");
                return n!=0;
            }
            float Float() {
                const auto bits=Word();
                float value;
                std::memcpy(&value,&bits,sizeof(value));
                Require(std::isfinite(value),"Invalid floating-point value in save.");
                return value;
            }
            std::string Text() {
                const auto n=Word();
                Require(n>0 && n<=128 && n<=bytes.size(),"Invalid world ID length.");
                std::string text(bytes.substr(0,n));
                bytes.remove_prefix(n);
                Require(text.find_first_not_of("0123456789-")==std::string::npos,"Invalid world ID.");
                return text;
            }
        };

        struct Snapshot {
            WorldConfig config;
            SavedCamera camera;
            Changes edits;
            SnowState snow;
        };

        std::string Encode(Snapshot& state) {
            const auto& config=state.config;
            const auto& w=config.world;
            const auto& v=config.view;
            const auto& sky=config.weather;
            const auto& cam=state.camera;
            Writer out;
            out.data="MGVW";
            // Write the oldest format that represents the current world.
            const bool partial = std::any_of(state.edits.begin(),state.edits.end(),[](const auto& chunk) {
                return std::any_of(chunk.second.begin(),chunk.second.end(),[](const auto& cell) {
                    return cell.second.waterLevel!=0;
                });
            });
            const auto& snow=state.snow;
            const bool covered=snow.depth!=0 || !snow.local.empty();
            out.Word(covered ? SnowFormat : partial ? 2 : 1);
            out.Text(WorldSave::Id(config));
            out.Word(config.slot);
            out.Word(w.seed);
            out.Word(w.generatorVersion);
            for (auto i : {w.minY,w.maxY,w.seaLevel,w.noiseStep,w.amplitude,
                           w.caveDepth,w.tunnelWidth,w.entrancePercent,v.radiusXZ,v.radiusY,
                           v.lod,v.fpsLimit,v.gpuTargetPercent.value_or(-1),int(sky.mode),
                           sky.intensity,sky.windAngle,sky.windSpeed}) out.Word(i);
            out.Word(sky.waterfalls);
            out.Word(cam.streaming);
            for (auto i : {cam.origin.x,cam.origin.y,cam.origin.z}) out.Word(i);
            for (auto f : {cam.position.x,cam.position.y,cam.position.z,
                           cam.angles.x,cam.angles.y,cam.angles.z}) out.Float(f);

            // Edits can precede generation and outlive an evicted request.
            // Resolve unknown bases on the writer, never on the render thread.
            std::size_t total=0;
            for (auto it=state.edits.begin();it!=state.edits.end();) {
                auto& cells=it->second;
                std::optional<VoxelChunk::Cells> base;
                for (auto cell=cells.begin();cell!=cells.end();) {
                    auto& delta=cell->second;
                    if (delta.pending) {
                        if (!base) base=VoxelTerrain::Generate(it->first,w);
                        delta.original=base->at(cell->first);
                    }
                    if (delta.type==delta.original && !delta.waterLevel) cell=cells.erase(cell);
                    else ++cell;
                }
                total+=cells.size();
                Require(total<=MaxChanges,"World exceeds save edit limit.");
                if (cells.empty()) it=state.edits.erase(it);
                else ++it;
            }
            out.Word(static_cast<unsigned>(state.edits.size()));
            for (const auto& [chunk,cells] : state.edits) {
                out.Word(chunk.x); out.Word(chunk.y); out.Word(chunk.z);
                out.Word(static_cast<unsigned>(cells.size()));
                for (const auto& [index,delta] : cells)
                    out.Word(unsigned(index)|(unsigned(delta.type)<<16)|(unsigned(delta.waterLevel)<<24));
            }
            if (covered) {
                Require(snow.local.size()<=MaxChanges,"World exceeds snow column limit.");
                out.Float(snow.depth);
                out.Word(static_cast<unsigned>(snow.local.size()));
                for (const auto& [xz,depth] : snow.local) {
                    out.Word(xz.first); out.Word(xz.second);
                    out.Float(depth);
                }
            }
            return std::move(out.data);
        }

        Snapshot Decode(std::string_view data,const std::string& id) {
            Require(data.substr(0,4)=="MGVW","Unknown save signature.");
            Reader in{data.substr(4)};
            const unsigned format=in.Word();
            Require(format>=1 && format<=SnowFormat,"Unsupported save format. Original file preserved.");
            Require(in.Text()==id,"World ID does not match its directory.");
            Snapshot result;
            auto& config=result.config;
            auto& w=config.world;
            auto& v=config.view;
            auto& sky=config.weather;
            config.slot=in.Word();
            w.seed=in.Word();
            w.generatorVersion=in.Word();
            for (auto field : {&w.minY,&w.maxY,&w.seaLevel,&w.noiseStep,&w.amplitude,
                               &w.caveDepth,&w.tunnelWidth,&w.entrancePercent,&v.radiusXZ,
                               &v.radiusY,&v.lod,&v.fpsLimit}) *field=in.Int();
            const auto target=in.Int();
            if (target!=-1) v.gpuTargetPercent=target;
            sky.mode=static_cast<Precipitation>(in.Int());
            sky.intensity=in.Int();
            sky.windAngle=in.Int();
            sky.windSpeed=in.Int();
            sky.waterfalls=in.Flag();
            config.Validate();
            Require(WorldSave::Id(config)==id,"Wrong settings for this world ID.");
            auto& cam=result.camera;
            cam.streaming=in.Flag();
            cam.origin={in.Int(),in.Int(),in.Int()};
            cam.position={in.Float(),in.Float(),in.Float()};
            cam.angles={in.Float(),in.Float(),in.Float()};
            for (auto p : {cam.origin.x,cam.origin.y,cam.origin.z})
                Require(p%N==0 && std::abs(double(p))<=INT_MAX-32*N,"Invalid camera origin.");
            for (auto p : {cam.position.x,cam.position.y,cam.position.z})
                Require(std::abs(p)<=4096.f,"Camera offset out of range.");
            const auto count=in.Word();
            Require(count<=MaxChanges && count<=in.bytes.size()/20,"Invalid chunk count.");
            std::size_t total=0;
            for (unsigned i=0;i<count;++i) {
                const ChunkCoord c{in.Int(),in.Int(),in.Int()};
                constexpr int limit=INT_MAX/N-2;
                Require(c.x>=-limit && c.x<=limit && c.z>=-limit && c.z<=limit &&
                        c.y>=ChunkIndex(w.minY) && c.y<=ChunkIndex(w.maxY),"Invalid chunk coordinates.");
                const auto n=in.Word();
                total+=n;
                Require(n && n<=VoxelChunk::Volume && total<=MaxChanges,"Invalid change count.");
                auto& cells=result.edits[c];
                Require(cells.empty(),"Duplicate chunk in save.");
                for (unsigned j=0;j<n;++j) {
                    const auto packed=in.Word(), index=packed&65535u, material=(packed>>16)&255u;
                    const auto level=static_cast<std::uint8_t>(packed>>24);
                    Require(index<VoxelChunk::Volume && material<BlockCount,"Invalid block in save.");
                    Require(!level || (format>=2 && BlockType(material)==BlockType::Water &&
                            level<VoxelWorld::FullWater),"Invalid water level in save.");
                    const int y=c.y*N+int(index/N%N);
                    Require(y>=w.minY && y<=w.maxY && !(w.HasCaves() && y==w.minY && !material),
                            "Saved edit is outside editable terrain.");
                    Require(cells.emplace(index,TerrainStream::Change{BlockType(material),{},false,level}).second,
                            "Duplicate saved block.");
                }
            }
            if (format==SnowFormat) {
                auto& snow=result.snow;
                snow.depth=in.Float();
                Require(snow.depth>0 && snow.depth<=Weather::MaxSnowDepth,"Invalid snow depth.");
                const auto n=in.Word();
                Require(n<=MaxChanges && in.bytes.size()==12ull*n,"Invalid snow column count.");
                for (unsigned i=0;i<n;++i) {
                    const std::pair<int,int> xz{in.Int(),in.Int()};
                    constexpr int limit=(INT_MAX/N-2)*N;
                    Require(xz.first>=-limit && xz.first<limit+N && xz.second>=-limit && xz.second<limit+N,
                            "Invalid snow column coordinates.");
                    const float depth=in.Float();
                    Require(depth>=0 && depth<snow.depth,"Invalid local snow depth.");
                    Require(snow.local.emplace(xz,depth).second,"Duplicate snow column.");
                }
            }
            Require(in.bytes.empty(),"Unexpected data after save.");
            return result;
        }

        std::string Read(const fs::path& path) {
            const auto size=fs::file_size(path);
            Require(size>=8 && size<=MaxBytes,"Save is empty, truncated or too large.");
            std::ifstream file(path,std::ios::binary);
            std::string data(static_cast<std::size_t>(size),'\0');
            Require(bool(file.read(data.data(),static_cast<std::streamsize>(size))),"Cannot read complete save.");
            Reader end{std::string_view(data).substr(data.size()-4)};
            const auto expected=end.Word();
            data.resize(data.size()-4);
            Require(Checksum(data)==expected,"Save checksum mismatch. Original file preserved.");
            return data;
        }

        std::string Last(const fs::path& path) {
            const auto data=Read(path);
            Require(data.substr(0,4)=="MGVL","Invalid last-world file.");
            Reader r{std::string_view(data).substr(4)};
            auto id=r.Text();
            Require(r.bytes.empty(),"Invalid last-world ID.");
            return id;
        }

        struct FileHandle {
            HANDLE handle;
            ~FileHandle() { if (handle!=INVALID_HANDLE_VALUE) CloseHandle(handle); }
        };

        void Replace(const fs::path& file,const std::string& data,bool existing) {
            const fs::path temp=file.wstring()+L".tmp";
            Writer output{data};
            output.Word(Checksum(data));
            {
                FileHandle h{CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,
                                         FILE_ATTRIBUTE_NORMAL,nullptr)};
                Require(h.handle!=INVALID_HANDLE_VALUE,"Cannot open temporary save for writing.");
                DWORD written=0;
                Require(WriteFile(h.handle,output.data.data(),DWORD(output.data.size()),&written,nullptr) &&
                        written==output.data.size() && FlushFileBuffers(h.handle),"Cannot flush temporary save.");
            }
            Require(Read(temp)==data,"Temporary save failed verification.");
            const DWORD flags=MOVEFILE_WRITE_THROUGH | (existing ? MOVEFILE_REPLACE_EXISTING : 0);
            Require(MoveFileExW(temp.c_str(),file.c_str(),flags)!=0,"Cannot publish save. Retry with F12.");
        }

        void Commit(const fs::path& root,const std::string& id,Snapshot& snapshot,
                    std::optional<std::uint32_t>& token) {
            const auto file=root/id/L"world.vxl";
            const auto last=root/L"last";
            const auto data=Encode(snapshot);
            Decode(data,id); // Validate the exact payload before touching the destination.
            fs::create_directories(root);
            FileHandle lock{CreateFileW((root/L"writer.lock").c_str(),GENERIC_WRITE,0,nullptr,
                                        OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr)};
            Require(lock.handle!=INVALID_HANDLE_VALUE,"Save folder busy or read-only.");
            const bool hadLast=fs::exists(last);
            const bool select=!hadLast || Last(last)!=id;
            if (token) {
                const auto prior=Read(file);
                Require(Checksum(prior)==*token,"Save changed on disk. Refusing to overwrite.");
            } else {
                Require(!fs::exists(file),"Another copy of this world already exists.");
                fs::create_directories(file.parent_path());
            }
            Replace(file,data,token.has_value());
            token=Checksum(data);
            if (select) {
                Writer marker{"MGVL"};
                marker.Text(id);
                Replace(last,marker.data,hadLast);
            }
        }
    }

    std::string WorldSave::Id(const WorldConfig& config) {
        const auto& w=config.world;
        std::string id=std::to_string(config.slot)+"-"+std::to_string(w.seed);
        // Keep this canonical ID in step with WorldSettings::Key.
        for (auto value : {int(w.generatorVersion),w.minY,w.maxY,w.seaLevel,w.noiseStep,w.amplitude})
            id+="-"+std::to_string(value);
        if (w.HasCaves())
            for (auto value : {w.caveDepth,w.tunnelWidth,w.entrancePercent}) id+="-"+std::to_string(value);
        return id;
    }

    fs::path WorldSave::DefaultRoot() {
        if (const auto custom=_wgetenv(L"MGPU_VOXELS_SAVES"); custom && *custom) return fs::absolute(custom);
        const auto local=_wgetenv(L"LOCALAPPDATA");
        Require(local && *local,"LOCALAPPDATA unavailable. Set MGPU_VOXELS_SAVES.");
        return fs::path(local)/L"MGPU-Voxels"/L"Worlds";
    }

    WorldSave::WorldSave(fs::path root,WorldConfig requested,bool resume)
        : root_(std::move(root)), initial_(requested) {
        requested.Validate();
        Require(!requested.stage6,"The reference profile does not use saves.");
        const auto last=root_/L"last";
        const bool returning=resume && fs::exists(last);
        id_=returning ? Last(last) : Id(requested);
        const auto dir=root_/id_;
        if (!returning && !fs::exists(dir)) {
            if (resume && fs::exists(root_/L"last.tmp"))
                throw std::runtime_error("Incomplete last-world selection. Choose --seed and --slot explicitly.");
            return;
        }
        const auto file=dir/L"world.vxl";
        Require(fs::exists(file),"World has no completed save. Check the directory before recovering.");
        const auto data=Read(file);
        auto loaded=Decode(data,id_);
        initial_=loaded.config;
        camera_=loaded.camera;
        loaded_=std::move(loaded.edits);
        snow_=std::move(loaded.snow);
        token_=Checksum(data);
    }

    void WorldSave::Finish() {
        if (!Busy()) return;
        try {
            auto result=writer_.get();
            token_=result.token; // The file may have committed even if selecting it failed.
            error_=std::move(result.error);
            if (error_.empty()) {
                saved_=submitted_;
                savedTerrain_=submittedTerrain_;
            }
        } catch (const std::exception& e) { error_=e.what(); }
    }

    void WorldSave::Update(const TerrainStream& terrain,const SavedCamera& camera,const SnowState& snow,
                           bool force,Clock::time_point now) {
        if (Busy() && writer_.wait_for(Clock::duration::zero())==std::future_status::ready) Finish();
        if (terrain.Revision()!=observed_ || snow.revision!=observedSnow_ || !camera_ || !(*camera_==camera)) {
            ++revision_;
            observed_=terrain.Revision();
            observedSnow_=snow.revision;
            camera_=camera;
        }
        const bool unloaded=evictions_!=terrain.Evictions();
        evictions_=terrain.Evictions();
        if (force) error_.clear();
        if (!error_.empty()) return;
        if (force || (unloaded && savedTerrain_!=observed_) || now>=next_) requested_=true;
        if (!requested_ || Busy()) return;
        requested_=false;
        next_=now+Interval;
        if (!Dirty()) return;
        try {
            Require(terrain.Config().SaveKey()==initial_.SaveKey(),"Refusing to mix different worlds.");
            submitted_=revision_;
            submittedTerrain_=observed_;
            Snapshot copy{terrain.Config(),camera,terrain.Edits(),snow};
            writer_=std::async(std::launch::async,
                [root=root_,id=id_,token=token_,copy=std::move(copy)]() mutable {
                    Result result{token,{}};
                    try { Commit(root,id,copy,result.token); }
                    catch (const std::exception& e) { result.error=e.what(); }
                    return result;
                });
        } catch (const std::exception& e) { error_=e.what(); }
    }

    bool WorldSave::Flush(const TerrainStream& terrain,const SavedCamera& camera,const SnowState& snow) {
        Finish();
        Update(terrain,camera,snow,true);
        Finish();
        return !Dirty() && error_.empty();
    }
}
