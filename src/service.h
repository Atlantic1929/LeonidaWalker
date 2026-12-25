// Everything the windows ask of the game's files, answered by the program itself on threads of its own: the archive tree, previews,
// search, the model viewer's models, the world's water map and shared textures. A question is a command with its arguments; the answer
// comes back to the thread that calls Poll.
#pragma once
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "decode.h"
#include "native_mesh.h"

class Service {
public:
    using Callback = std::function<void(Reply&)>;
    Service(std::shared_ptr<NativeMeshes> meshes, const world_index::Paths& paths);
    ~Service();
    // args: JSON without its braces. tag: waiting questions with the same one are dropped
    void Ask(const std::string& cmd, const std::string& args, Callback cb, const std::string& tag = "");
    void Poll();
    bool busy() const;
    std::string busyWhat() const;
    Reply Answer(const std::string& cmd, const json::Value& args);        // here and now, on any thread; throws

private:
    using Place = rpf9::Archives::Place; using Bytes = std::shared_ptr<const std::vector<uint8_t>>;
    struct Job { std::string cmd, args, tag; Callback cb; }; struct Queue { std::deque<Job> jobs; std::string now; };
    void Loop(Queue& q);
    json::Value Row(const std::string& label, const Place& p);
    Place Node(const json::Value& id); Bytes Data(const json::Value& id, const Place& p);
    std::string Type(const Place& p); const rpf9::Names& names(); const rpf9::Archives::Catalogue& everything(); const decode::Names& words();
    Reply Shared(), Water(), Roots(), Tiles(), Children(const json::Value& a), Search(const json::Value& a), Preview(const json::Value& a), Texture(const json::Value& a), Mesh(const json::Value& a), Find(const json::Value& a), Model(const json::Value& a);

    std::shared_ptr<NativeMeshes> meshes_; world_index::Paths paths_; std::wstring data_;
    std::mutex nodesM_; std::deque<Place> nodes_; int keptId_ = -1; Bytes kept_;
    std::once_flag refreshOnce_, namesOnce_, everythingOnce_, wordsOnce_, placedOnce_; std::unique_ptr<rpf9::Names> names_; rpf9::Archives::Catalogue everything_; decode::Names words_;
    struct Placed { std::string name, path; int drawable; }; std::vector<Placed> placed_;
    mutable std::mutex m_; std::condition_variable cv_; Queue quick_, slow_; std::vector<std::pair<Callback, Reply>> done_; bool quit_ = false; std::vector<std::thread> threads_;
};

// --service-check list.txt folder [threads]: what the archive browser would show of each member listed ("path TAB version")
int ServiceCheck(const world_index::Paths& paths, const std::wstring& list, const std::wstring& out, int threads);
