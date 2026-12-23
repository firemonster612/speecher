#!/usr/bin/env python3
"""Make the model file Silent dictation downloads (lipReadingModel() in src/core/LocalModelCatalog.cpp).

    uv run --with numpy --with gguf --with tflite --with safetensors scripts/make-lip-model.py \
        <checkpoint_last.pt> <flare-large-encoder-2.safetensors> <face_landmarker.task> <out.gguf>

It holds two things, both read by src/lips:
- FLARE Large's inference weights (MIT), 8-bit where they multiply. checkpoint_last.pt is
  exp_22_2_large/finetuned/checkpoints/checkpoint_last.pt at FLARE_SOURCE. Its encoder's weights come from
  ENCODER_SOURCE instead, which was trained on from them for poor light (docs/adr/0016-silent-dictation.md).
- MediaPipe's face detector and face mesh (Apache 2.0), from the task bundle at MEDIAPIPE_SOURCE. Each network is a
  list of steps in the metadata, `tracker.<network>.steps`, seven numbers a step: operation, output, input, second
  input or weight, bias, stride, and 1 where the padding is SAME. Weights are the tensors `tracker.<network>.<number>`.
"""
import io
import math
import pickle
import sys
import zipfile
from collections import OrderedDict
from hashlib import sha256
from pathlib import Path

import gguf
import numpy as np
import tflite
from safetensors.numpy import load_file

FLARE_SOURCE = "https://huggingface.co/Anony94/FLARE-checkpoints/tree/4274a85d71186eda7ac425e13e0de27596b3265a"
FLARE_SHA256 = "ceaaf364ab47cda05dddc05dc109752cede57c989d7f9481b765e29e227cbf25"
ENCODER_SOURCE = ("https://github.com/firemonster612/speecher/releases/download/lip-reading-model-1/"
                  "flare-large-encoder-2.safetensors")
ENCODER_SHA256 = "5943db7fa69c9999958bf848309e07f7b8cf7a3e10f7e5a5fe91eee0113e95f5"
MEDIAPIPE_SOURCE = "https://storage.googleapis.com/mediapipe-models/face_landmarker/face_landmarker/float16/1/face_landmarker.task"
MEDIAPIPE_SHA256 = "64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff"

# src/lips/FaceTracker.cpp's Operation, in its order.
MULTIPLY, CONVOLVE, CONVOLVE_ALONE, PRELU, RELU, ADD, WIDEN, POOL = range(8)

# What the network's parts are called here, after the encoder's prefix is gone.
RENAMED = [("feature_extractor_video_", ""), (".resnet.trunk.", "."), (".resnet.frontend3D.0.", ".stem."),
           (".resnet.frontend3D.1.", ".stem_norm."), ("downsample_layers", "down"), ("encoder.layers.", "enc."),
           ("self_attn.", "attn."), ("conv.net.0.", "conv.norm1."), ("conv.net.1.", "conv.in."),
           ("conv.net.4.conv.", "conv.depthwise."), ("conv.net.6.", "conv.norm2."), ("conv.net.8.", "conv.out."),
           ("input_layernorm", "norm"), ("post_layernorm", "norm_out")]
RENAMED_DECODER = [("layers.", ""), ("self_attn_layer_norm", "norm1"), ("encoder_attn_layer_norm", "norm2"),
                   ("final_layer_norm", "norm3"), ("encoder_attn", "cross"), ("self_attn", "attn")]
ENCODER = "encoder.w2v_model."
ENCODER_PARTS = ("feature_extractor_video_face.", "feature_extractor_video_lip.", "layer_norm.", "post_extract_proj.",
                 "encoder.")


def checked(path, digest):
    with open(path, "rb") as file:
        h = sha256()
        while chunk := file.read(1 << 20):
            h.update(chunk)
    if h.hexdigest() != digest:
        sys.exit(f"{path} is not the file this script is for")
    return path


class Fields:
    """Stands in for the training code's classes, which must not run."""

    def __setstate__(self, state):
        self.fields = state


class Index(pickle.Unpickler):
    """A checkpoint's tensors by where they are in it, without running anything else in it."""
    known = {("collections", "OrderedDict"): OrderedDict,
             ("torch._utils", "_rebuild_tensor_v2"): lambda storage, offset, shape, *_: (storage, offset, shape),
             ("torch", "FloatStorage"): "<f4", ("torch", "DoubleStorage"): "<f8",
             ("fairseq.data.dictionary", "Dictionary"): Fields,
             ("fairseq.data.encoders.sentencepiece_bpe", "SentencepieceBPE"): Fields,
             ("sentencepiece", "SentencePieceProcessor"): Fields,
             ("_codecs", "encode"): lambda text, _: text.encode("latin1")}

    def find_class(self, module, name):
        return self.known[module, name]

    def persistent_load(self, entry):
        _, dtype, key, _, count = entry
        return dtype, key, count


def renamed(name, table):
    for old, new in table:
        name = name.replace(old, new)
    return name


def add(writer, name, values):
    values = np.ascontiguousarray(values.astype(np.float32))
    if values.ndim == 2 and name.endswith(".weight") and values.shape[1] % 32 == 0:
        eight_bit = gguf.GGMLQuantizationType.Q8_0
        writer.add_tensor(name, gguf.quants.quantize(values, eight_bit), raw_dtype=eight_bit)
    else:
        writer.add_tensor(name, values)


def add_lip_reader(writer, path, encoder):
    with zipfile.ZipFile(checked(path, FLARE_SHA256)) as archive:
        index = Index(io.BytesIO(archive.read("archive/data.pkl"))).load()
        writer.add_array("tokenizer.ggml.tokens", index["task_state"]["target_dictionary"].fields["symbols"])

        def values(tensor):
            (dtype, key, count), offset, shape = tensor
            assert offset == 0 and math.prod(shape) == count
            return np.frombuffer(archive.read(f"archive/data/{key}"), dtype).reshape(shape)

        for name, tensor in index["model"].items():
            if name.startswith("decoder.") and not name.endswith("_float_tensor"):
                add(writer, "dec." + renamed(name.removeprefix("decoder."), RENAMED_DECODER), values(tensor))
            elif name.startswith(ENCODER) and name.removeprefix(ENCODER).startswith(ENCODER_PARTS):
                v = encoder[name.removeprefix(ENCODER)]
                assert v.shape == tuple(tensor[2])
                name = renamed(name.removeprefix(ENCODER), RENAMED)
                # Convolutions whose steps are as long as their kernels are products with a patch's numbers, and
                # those a channel has to itself want the channels side by side.
                if name.endswith("stem.weight"):
                    v = v.reshape(v.shape[0], -1)
                elif ".down." in name and v.ndim == 4:
                    v = v.transpose(0, 2, 3, 1).reshape(v.shape[0], -1)
                elif name.endswith("dwconv.weight"):
                    v = v[:, 0].transpose(1, 2, 0)
                elif name.endswith("conv.depthwise.weight"):
                    name = name.replace(".weight", ".kernel")
                    v = v[:, 0].transpose(1, 0)
                add(writer, name, v)


def add_network(writer, name, data, outputs):
    model = tflite.Model.GetRootAsModel(data, 0)
    graph = model.Subgraphs(0)
    kinds = {number: kind for kind, number in vars(tflite.BuiltinOperator).items() if isinstance(number, int)}
    held, steps, written = {}, [], set()

    def constant(number):
        tensor = graph.Tensors(number)
        dtype = {tflite.TensorType.FLOAT16: np.float16, tflite.TensorType.FLOAT32: np.float32,
                 tflite.TensorType.INT32: np.int32}[tensor.Type()]
        return np.frombuffer(model.Buffers(tensor.Buffer()).DataAsNumpy().tobytes(), dtype).reshape(tensor.ShapeAsNumpy())

    def weight(number, arranged):
        if number not in written:
            written.add(number)
            values = held[number] if number in held else constant(number)
            writer.add_tensor(f"tracker.{name}.{number}", np.ascontiguousarray(arranged(values).astype(np.float32)))
        return number

    def flat(values):
        return values.reshape(-1)

    def options(operator, kind):
        chosen = kind()
        chosen.Init(operator.BuiltinOptions().Bytes, operator.BuiltinOptions().Pos)
        return chosen

    for index in range(graph.OperatorsLength()):
        operator = graph.Operators(index)
        code = model.OperatorCodes(operator.OpcodeIndex())
        kind = kinds[max(code.BuiltinCode(), code.DeprecatedBuiltinCode())]
        inputs = [int(number) for number in operator.InputsAsNumpy()]
        output = int(operator.OutputsAsNumpy()[0])
        if kind == "DEQUANTIZE":
            held[output] = constant(inputs[0])
        elif kind == "CONV_2D":
            chosen = options(operator, tflite.Conv2DOptions)
            one_pixel = held[inputs[1]].shape[1] == 1
            arranged = (lambda v: v[:, 0, 0]) if one_pixel else (lambda v: v.transpose(0, 3, 1, 2))
            steps += [MULTIPLY if one_pixel else CONVOLVE, output, inputs[0], weight(inputs[1], arranged),
                      weight(inputs[2], flat), chosen.StrideW(), int(chosen.Padding() == tflite.Padding.SAME)]
        elif kind == "DEPTHWISE_CONV_2D":
            chosen = options(operator, tflite.DepthwiseConv2DOptions)
            steps += [CONVOLVE_ALONE, output, inputs[0], weight(inputs[1], lambda v: v.transpose(1, 2, 3, 0)),
                      weight(inputs[2], flat),
                      chosen.StrideW(), int(chosen.Padding() == tflite.Padding.SAME)]
        elif kind == "PRELU":
            steps += [PRELU, output, inputs[0], weight(inputs[1], flat), 0, 1, 0]
        elif kind == "RELU":
            steps += [RELU, output, inputs[0], 0, 0, 1, 0]
        elif kind == "ADD":
            steps += [ADD, output, inputs[0], inputs[1], 0, 1, 0]
        elif kind == "PAD":  # only ever by channels, after the others
            steps += [WIDEN, output, inputs[0], int(constant(inputs[1])[3, 1]), 0, 1, 0]
        elif kind == "MAX_POOL_2D":  # only ever by two
            steps += [POOL, output, inputs[0], 0, 0, 2, 0]
        else:  # what joins the outputs up, which FaceTracker does itself
            assert kind in ("RESHAPE", "CONCATENATION", "LOGISTIC"), kind
    writer.add_array(f"tracker.{name}.steps", [int(number) for number in steps])
    writer.add_uint32(f"tracker.{name}.input", int(graph.InputsAsNumpy()[0]))
    writer.add_array(f"tracker.{name}.outputs", outputs)


def main():
    checkpoint, encoder, task, out = sys.argv[1:]
    writer = gguf.GGUFWriter(out, "flare")
    writer.add_name("FLARE Large, trained on for poor light, with MediaPipe's face tracker")
    writer.add_license("MIT AND Apache-2.0")
    writer.add_string("general.source.url", f"{FLARE_SOURCE} {ENCODER_SOURCE} {MEDIAPIPE_SOURCE}")
    add_lip_reader(writer, checkpoint, load_file(checked(encoder, ENCODER_SHA256)))
    with zipfile.ZipFile(checked(task, MEDIAPIPE_SHA256)) as bundle:
        # The scores, then the boxes, each at its two sizes.
        add_network(writer, "detector", bundle.read("face_detector.tflite"), [160, 163, 166, 169])
        # The points, and how sure it is that they are a face's.
        add_network(writer, "mesh", bundle.read("face_landmarks_detector.tflite"), [473, 472])
    writer.write_header_to_file()
    writer.write_kv_data_to_file()
    writer.write_tensors_to_file()
    writer.close()
    digest = sha256(Path(out).read_bytes()).hexdigest()
    print(f"{digest}  {out}  {Path(out).stat().st_size} bytes")


if __name__ == "__main__":
    main()
