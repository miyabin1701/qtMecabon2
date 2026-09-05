// 組み込みステップ2: 共有BERTエンコーダ(bert_encoder.onnx)のC++推論ラッパー。
// export_encoder_onnx.pyで書き出したONNXグラフをOnnxRuntime C++ APIでロードし、
// input_ids/attention_maskからlast_hidden_stateを得る。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <onnxruntime_cxx_api.h>

class BertEncoderSession {
public:
    explicit BertEncoderSession(const std::wstring& onnxPath)
        : env_(ORT_LOGGING_LEVEL_WARNING, "vocab_head_encoder"),
          session_(env_, onnxPath.c_str(), makeSessionOptions()) {}

    // input_ids/attention_maskは同じ長さ(seq_len)のトークン列(バッチサイズ1固定)。
    // 戻り値は last_hidden_state を (seq_len x hidden_dim) の行優先配列で返す。
    std::vector<float> run(const std::vector<int64_t>& inputIds,
                            const std::vector<int64_t>& attentionMask,
                            int64_t& outSeqLen,
                            int64_t& outHiddenDim) {
        const int64_t seqLen = static_cast<int64_t>(inputIds.size());
        const std::array<int64_t, 2> shape{1, seqLen};

        Ort::MemoryInfo memInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        std::vector<int64_t> idsCopy = inputIds;
        std::vector<int64_t> maskCopy = attentionMask;

        std::array<Ort::Value, 2> inputTensors{
            Ort::Value::CreateTensor<int64_t>(memInfo, idsCopy.data(), idsCopy.size(), shape.data(), shape.size()),
            Ort::Value::CreateTensor<int64_t>(memInfo, maskCopy.data(), maskCopy.size(), shape.data(), shape.size()),
        };

        static const char* inputNames[] = {"input_ids", "attention_mask"};
        static const char* outputNames[] = {"last_hidden_state"};

        auto outputs = session_.Run(Ort::RunOptions{nullptr}, inputNames, inputTensors.data(), inputTensors.size(),
                                     outputNames, 1);

        Ort::Value& out = outputs.front();
        auto outShape = out.GetTensorTypeAndShapeInfo().GetShape();  // (1, seq_len, hidden_dim)
        outSeqLen = outShape[1];
        outHiddenDim = outShape[2];

        const float* data = out.GetTensorData<float>();
        return std::vector<float>(data, data + outSeqLen * outHiddenDim);
    }

private:
    static Ort::SessionOptions makeSessionOptions() {
        Ort::SessionOptions opts;
        opts.SetIntraOpNumThreads(1);
        opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        return opts;
    }

    Ort::Env env_;
    Ort::Session session_;
};
