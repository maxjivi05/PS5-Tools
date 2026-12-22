#include "dxbc_guard.h"

namespace dxvk {

  namespace {

    constexpr uint32_t MaxRegisters = 4096;
    constexpr uint32_t MaxGroupMemory = 32768;
    constexpr uint32_t MaxGroupMemoryBlocks = 64;
    constexpr uint32_t MaxGroupThreads = 1024;

    void require(bool ok) {
      if (!ok)
        throw DxvkError("DxbcGuard: Unsupported shader");
    }

    void checkIndex(const DxbcRegIndex& index, uint32_t limit, bool dynamic);

    void checkRegister(const DxbcRegister& reg) {
      switch (reg.type) {
        case DxbcOperandType::Temp:
          require(reg.idxDim == 1);
          return checkIndex(reg.idx[0], MaxRegisters, false);

        case DxbcOperandType::IndexableTemp:
          require(reg.idxDim == 2);
          checkIndex(reg.idx[0], MaxRegisters, false);
          return checkIndex(reg.idx[1], MaxRegisters, true);

        case DxbcOperandType::ConstantBuffer:
          require(reg.idxDim == 2);
          checkIndex(reg.idx[0], 14, false);
          return checkIndex(reg.idx[1], MaxRegisters + 1, true);

        case DxbcOperandType::ImmediateConstantBuffer:
          require(reg.idxDim == 1);
          return checkIndex(reg.idx[0], MaxRegisters, true);

        case DxbcOperandType::Sampler:
          require(reg.idxDim == 1);
          return checkIndex(reg.idx[0], 16, false);

        case DxbcOperandType::Resource:
          require(reg.idxDim == 1);
          return checkIndex(reg.idx[0], 128, false);

        case DxbcOperandType::UnorderedAccessView:
          require(reg.idxDim == 1);
          return checkIndex(reg.idx[0], 64, false);

        case DxbcOperandType::ThreadGroupSharedMemory:
          require(reg.idxDim == 1);
          return checkIndex(reg.idx[0], MaxGroupMemoryBlocks, false);

        case DxbcOperandType::Imm32:
        case DxbcOperandType::Null:
        case DxbcOperandType::InputThreadId:
        case DxbcOperandType::InputThreadGroupId:
        case DxbcOperandType::InputThreadIdInGroup:
        case DxbcOperandType::InputThreadIndexInGroup:
          return require(reg.idxDim == 0);

        default:
          require(false);
      }
    }

    void checkIndex(const DxbcRegIndex& index, uint32_t limit, bool dynamic) {
      require(index.offset >= 0 && uint32_t(index.offset) < limit);

      if (index.relReg) {
        require(dynamic && index.relReg->type == DxbcOperandType::Temp);
        checkRegister(*index.relReg);
      }
    }

    void checkDeclaration(const DxbcShaderInstruction& ins) {
      switch (ins.op) {
        case DxbcOpcode::DclGlobalFlags:
        case DxbcOpcode::DclConstantBuffer:
        case DxbcOpcode::DclSampler:
        case DxbcOpcode::DclResource:
        case DxbcOpcode::DclResourceRaw:
        case DxbcOpcode::DclUavTyped:
        case DxbcOpcode::DclUavRaw:
        case DxbcOpcode::DclInput:
          return;

        case DxbcOpcode::DclResourceStructured:
        case DxbcOpcode::DclUavStructured:
          return require(ins.imm[0].u32 >= 4 && ins.imm[0].u32 <= 2048);

        case DxbcOpcode::DclTemps:
          return require(ins.imm[0].u32 <= MaxRegisters);

        case DxbcOpcode::DclIndexableTemp:
          return require(ins.imm[0].u32 < MaxRegisters
                      && ins.imm[1].u32 >= 1 && ins.imm[1].u32 <= MaxRegisters
                      && ins.imm[2].u32 >= 1 && ins.imm[2].u32 <= 4);

        case DxbcOpcode::DclThreadGroupSharedMemoryRaw:
          return require(ins.imm[0].u32 >= 4 && ins.imm[0].u32 <= MaxGroupMemory);

        case DxbcOpcode::DclThreadGroupSharedMemoryStructured:
          return require(ins.imm[0].u32 >= 4 && ins.imm[0].u32 <= 2048
                      && ins.imm[1].u32 >= 1 && ins.imm[1].u32 <= MaxGroupMemory / ins.imm[0].u32);

        case DxbcOpcode::DclThreadGroup:
          for (uint32_t i = 0; i < 3; i++)
            require(ins.imm[i].u32 >= 1 && ins.imm[i].u32 <= MaxGroupThreads);
          return require(ins.imm[0].u32 * ins.imm[1].u32 <= MaxGroupThreads
                      && ins.imm[0].u32 * ins.imm[1].u32 * ins.imm[2].u32 <= MaxGroupThreads);

        default:
          require(false);
      }
    }

    void checkInstruction(const DxbcShaderInstruction& ins) {
      switch (ins.opClass) {
        case DxbcInstClass::Declaration:
          checkDeclaration(ins);
          break;

        case DxbcInstClass::CustomData:
          return require(ins.customDataType != DxbcCustomDataClass::ImmConstBuf
                      || ins.customDataSize <= MaxRegisters * 4);

        case DxbcInstClass::ControlFlow:
        case DxbcInstClass::Atomic:
        case DxbcInstClass::Barrier:
        case DxbcInstClass::BitExtract:
        case DxbcInstClass::BitInsert:
        case DxbcInstClass::BitScan:
        case DxbcInstClass::BufferQuery:
        case DxbcInstClass::BufferLoad:
        case DxbcInstClass::BufferStore:
        case DxbcInstClass::ConvertFloat16:
        case DxbcInstClass::NoOperation:
        case DxbcInstClass::TextureQuery:
        case DxbcInstClass::TextureFetch:
        case DxbcInstClass::TextureGather:
        case DxbcInstClass::TextureSample:
        case DxbcInstClass::TypedUavLoad:
        case DxbcInstClass::TypedUavStore:
        case DxbcInstClass::VectorAlu:
        case DxbcInstClass::VectorCmov:
        case DxbcInstClass::VectorCmp:
        case DxbcInstClass::VectorDot:
        case DxbcInstClass::VectorIdiv:
        case DxbcInstClass::VectorImul:
        case DxbcInstClass::VectorShift:
        case DxbcInstClass::VectorSinCos:
          break;

        default:
          require(false);
      }

      for (uint32_t i = 0; i < ins.dstCount; i++)
        checkRegister(ins.dst[i]);

      for (uint32_t i = 0; i < ins.srcCount; i++)
        checkRegister(ins.src[i]);
    }

  }


  void dxbcGuard(const DxbcShex& shader) {
    require(shader.programInfo().type() == DxbcProgramType::ComputeShader);

    DxbcCodeSlice slice = shader.slice();
    DxbcDecodeContext decoder;

    while (!slice.atEnd()) {
      decoder.decodeInstruction(slice);
      checkInstruction(decoder.getInstruction());
    }
  }

}
