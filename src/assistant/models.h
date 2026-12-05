// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// The models VCSIDE can offer to download, where they are kept, and the download itself.
// Nothing is downloaded without the user's confirmation, and every file is checked against the
// SHA-256 pinned in data/assistant/models.json before it is used.
#pragma once
#include <cstdint>
#include <future>
#include <string>
#include <vector>

#include "child_process.h"

namespace vcs::assistant {

struct CatalogModel {
  std::string id, name, sizeClass, file, url, sha256, license, note;
  int64_t bytes = 0;
  int memoryGb = 0;  // memory the model needs to run comfortably
  double billions = 0;  // its parameters, in billions (0: not given)
  bool thinking = false;  // it can reason before it answers (Qwen3's thinking mode); off unless the user picks a level
  // The level it reasons at in Agent mode when the user picked none ("agent_reasoning": "low", "medium" or "high"), where that was
  // measured to help; empty: off there too.
  std::string agentReasoning;
  // The computer's memory (GB) from which this is the model recommended ("recommended_from_gb" in the catalogue); -1: never.
  // The recommendation is the model with the highest threshold that the computer reaches and that fits.
  int recommendedFromGb = -1;
  // Embedding models only (the "embedding_models" list): how the helper pools the vectors, what goes in
  // front of a question and of a document, and the cosine similarity below which a match is not kept.
  std::string pooling, queryPrefix, documentPrefix;
  double minSimilarity = 0.4;
};

// data/assistant/models.json. Empty if the file is missing or malformed.
std::vector<CatalogModel> loadCatalog(const std::string& jsonPath);
// The catalogue's model with this id, or whose file has this name (the last part of a path to it); nullptr if none.
const CatalogModel* findCatalogModel(const std::vector<CatalogModel>& catalog, const std::string& idOrFile);
// The embedding models (data/assistant/models.json, "embedding_models"), with the same checks.
std::vector<CatalogModel> loadEmbeddingCatalog(const std::string& jsonPath);
// The folder the models live in (inside the user's settings folder).
std::string modelsDir();
std::string modelPath(const CatalogModel& model);          // where the file goes
bool isInstalled(const CatalogModel& model);               // present, complete and verified earlier
// A device the helper can run a model on, as it reports them (`llama-server --list-devices`).
struct Device {
  std::string id, name;           // "MTL0", "Apple M1 Pro"
  int64_t totalMiB = 0, freeMiB = 0;
  bool gpu = false;               // false for the CPU-side libraries (BLAS, Accelerate)
};
// What the machine offers to run a model.
struct Hardware {
  int ramGb = 0, cpuThreads = 0;
  std::vector<Device> devices;
  bool probed = false;            // the helper has been asked
  const Device* bestGpu() const;  // the GPU with the most free memory, or nullptr
};
// Reads the helper's device list. Lines that are not "<id>: <name> (<total> MiB, <free> MiB free)" are ignored.
std::vector<Device> parseDeviceList(const std::string& helperOutput);
// Physical memory (GB) and logical CPUs; devices stay empty until probeDevices.
Hardware basicHardware();
// Runs `<helper> --list-devices` (a second or two): call it off the UI thread.
std::vector<Device> probeDevices(const std::string& helperPath);

struct Recommendation {
  const CatalogModel* model = nullptr;
  bool onGpu = false;
  std::string device;             // the GPU it runs on ("Apple M1 Pro"); empty on the CPU
  double memoryGb = 0;            // the GPU's free memory, or the computer's memory
};
// The model recommended for this computer: of the catalogue's models with a threshold ("recommended_from_gb"), the one with the
// highest threshold not above the computer's memory that runs well here: entirely on the best GPU when one has room for it,
// otherwise on the CPU within 60% of the RAM. If none of them fits, nothing; a catalogue with no thresholds offers its first
// model. The larger models stay in the list for whoever wants them.
Recommendation recommend(const std::vector<CatalogModel>& catalog, const Hardware& hardware);
// Whether a model runs well here, by the same rule: on the best GPU when it has room for it, or on the CPU within 60% of the
// RAM. True while the hardware is not known yet.
bool fitsHere(const CatalogModel& model, const Hardware& hardware);
std::string formatBytes(int64_t bytes);  // "4.7 GB"

// One download at a time, with curl (macOS, Windows 10+ and nearly every Linux have it).
class Download {
 public:
  enum class State { Idle, Running, Verifying, Done, Failed };
  ~Download() {
    cancel();
    if (verification_.valid()) verification_.wait();
  }
  bool available() const;                      // curl found
  void start(const CatalogModel& model);       // resumes a partial file
  void cancel();                               // keeps the partial file so it can resume
  void poll();                                 // per frame
  State state() const { return state_; }
  double progress() const;                     // 0..1
  const std::string& error() const { return error_; }
  const CatalogModel& model() const { return model_; }

 private:
  Job job_;
  State state_ = State::Idle;
  CatalogModel model_;
  std::string error_;
  std::string partial_;
  std::future<std::string> verification_;
};

}  // namespace vcs::assistant
