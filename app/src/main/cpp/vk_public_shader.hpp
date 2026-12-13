#pragma once
#include "model.hpp"
#include "vk_capture.hpp"
#include "vk_shader_regex.hpp"
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Trusted library metadata connects two different shader languages. A PC hash
// alone is never a Vulkan selector. Check the recorded module AND the use of
// each declared slot, once when the pipeline or the shared library changes.
namespace ms::vkshader::evidence {
using regex::Instruction;
struct Identity {
 uint32_t crc32c=0,crc32=0,bytes=0;
 std::string entry;
 bool matches(const std::vector<uint32_t>& code,std::string_view name,uint32_t hash)const{
  return crc32c==hash&&bytes==code.size()*4&&name==entry&&
         ms::crc32(reinterpret_cast<const uint8_t*>(code.data()),bytes)==crc32;
 }
};
struct Sample {
 std::string pc;
 vkcap::ResourceSlot slot;
 std::set<uint32_t> observedHashes{};
};
struct Field {
 std::string pc;
 uint32_t element=0;
 vkcap::ResourceSlot slot{};
 uint32_t byte=0;
 // Optional public variables are part of the audited, ordered UI contract.
 // The original INI still chooses if/when store runs and its destination.
 std::string active,count,total,adjust;
};
struct Fragment {
 Identity module;
 std::string pc;
 std::vector<Sample> textures;
 std::vector<Field> fields;
};

struct Flow : regex::Module {
 std::map<uint32_t,size_t> definitions;
 std::map<std::pair<uint32_t,uint32_t>,uint32_t> decorations;
 std::map<std::tuple<uint32_t,uint32_t,uint32_t>,uint32_t> members;
 std::vector<size_t> stores;
 std::vector<uint32_t> exits;
 size_t begin=0,end=0;
 static unsigned opcode(const Instruction& x){return x[0]&0xffff;}
 Flow(const std::vector<uint32_t>& code,std::string_view entry,SpvExecutionModel stage):Module(code,entry,stage){
  if(entries!=1)throw std::runtime_error("公共着色器入口存在歧义");
  bool inside=false;
  uint32_t block=0;
  for(size_t i=0;i<instructions.size();++i){
   const auto& x=instructions[i];
   const auto op=opcode(x);
   if(x.is(SpvOpDecorate,4))decorations[{x[1],x[2]}]=x[3];
   if(x.is(SpvOpMemberDecorate,5))members[{x[1],x[2],x[3]}]=x[4];
   if(x.is(SpvOpFunction,5)){inside=x[2]==main;if(inside)begin=i;}
   if(!inside&&i>=function)continue;
   if(x.is(SpvOpFunctionEnd,1)){end=i;break;}
   if(x.is(SpvOpLabel,2))block=x[1];
   if(x.is(SpvOpReturn,1)||x.is(SpvOpKill,1)||x.is(SpvOpReturnValue,2))exits.push_back(block);
   if(op==SpvOpStore&&x.length>=3)stores.push_back(i);
   if(op>=SpvOpTypeVoid&&op<=SpvOpTypeFunction)definitions.emplace(x[1],i);
   else if(op==SpvOpConstant||op==SpvOpVariable||op==SpvOpLoad||op==SpvOpAccessChain||
           op==SpvOpInBoundsAccessChain||op==SpvOpExtInst||op==SpvOpPhi||
           (op>=SpvOpVectorExtractDynamic&&op<=SpvOpImageRead)||
           (op>=SpvOpConvertFToU&&op<=SpvOpFwidthCoarse))definitions.emplace(x[2],i);
  }
  if(!begin||!end||exits.empty())throw std::runtime_error("公共着色器控制流不完整");
 }
 const Instruction& def(uint32_t id)const{
  const auto at=definitions.find(id);
  if(at==definitions.end())throw std::runtime_error("未证实的 SPIR-V 值来源");
  return instructions[at->second];
 }
 std::optional<uint32_t> decoration(uint32_t id,unsigned tag)const{
  const auto at=decorations.find({id,tag});
  if(at==decorations.end())return {};
  return at->second;
 }
 uint32_t literal(uint32_t id)const{
  const auto& value=def(id);
  if(!value.is(SpvOpConstant,4)||!def(value[1]).is(SpvOpTypeInt,4)||def(value[1])[2]!=32)
   throw std::runtime_error("公共资源索引不是静态 32 位整数");
  return value[3];
 }
 bool unconditional(size_t index)const{
  for(auto target:exits){
   bool local=false;
   for(auto i=index;i>begin;--i)if(instructions[i].is(SpvOpLabel,2)){local=instructions[i][1]==target;break;}
   if(!local&&!dominates(index,target))return false;
  }
  return true;
 }
 // Follow only value operands. Literals such as lanes, opcodes, and shuffle
 // masks must never be mistaken for result IDs.
 bool reaches(uint32_t value,uint32_t source)const{
  std::set<uint32_t> seen;
  std::vector<uint32_t> pending{value};
  while(!pending.empty()&&seen.size()<4096){
   const auto id=pending.back();pending.pop_back();
   if(id==source)return true;
   if(!seen.insert(id).second||!definitions.count(id))continue;
   const auto& x=def(id);
   const auto op=opcode(x);
   unsigned first=3,last=x.length;
   if(op==SpvOpCompositeExtract||op==SpvOpCopyObject)last=4;
   else if(op==SpvOpVectorShuffle||op==SpvOpCompositeInsert)last=5;
   else if(op==SpvOpExtInst)first=5;
   else if(op!=SpvOpCompositeConstruct&&!(op>=SpvOpConvertFToU&&op<=SpvOpFwidthCoarse))continue;
   for(auto i=first;i<last&&i<x.length;++i)pending.push_back(x[i]);
  }
  return false;
 }
 bool outputs(uint32_t value)const{
  for(auto i:stores){
   const auto& x=instructions[i];
   const auto it=definitions.find(x[1]);
   if(it==definitions.end())continue;
   const auto& ptr=instructions[it->second];
   if(opcode(ptr)==SpvOpVariable&&ptr[3]==SpvStorageClassOutput&&
      decoration(ptr[2],SpvDecorationLocation)&&unconditional(i)&&reaches(x[2],value))return true;
  }
  return false;
 }
 uint32_t descriptor(const vkcap::ResourceSlot& slot,SpvStorageClass storage)const{
  uint32_t result=0;
  for(size_t i=types;i<function;++i){
   const auto& x=instructions[i];
   if(opcode(x)!=SpvOpVariable||x[3]!=unsigned(storage)||
      decoration(x[2],SpvDecorationDescriptorSet)!=slot.set||decoration(x[2],SpvDecorationBinding)!=slot.binding)continue;
   if(result)return 0;
   result=x[2];
  }
  return result;
 }
 // Derive the byte address from the actual SPIR-V member decorations,
 // not the DX register number. Only fixed-index 32-bit scalar loads qualify.
 std::optional<uint32_t> fieldOffset(uint32_t address,uint32_t block)const{
  const auto& chain=def(address);
  if((opcode(chain)!=SpvOpAccessChain&&opcode(chain)!=SpvOpInBoundsAccessChain)||chain[3]!=block)return {};
  const auto& pointer=def(def(block)[1]);
  if(!pointer.is(SpvOpTypePointer,4)||pointer[2]!=SpvStorageClassUniform)return {};
  uint32_t type=pointer[3];
  uint64_t offset=0;
  for(unsigned i=4;i<chain.length;++i){
   const auto part=literal(chain[i]);
   const auto& layout=def(type);
   if(opcode(layout)==SpvOpTypeStruct){
    const auto at=members.find({type,part,SpvDecorationOffset});
    if(at==members.end()||part>=layout.length-2)return {};
    offset+=at->second;type=layout[2+part];
   }else if(layout.is(SpvOpTypeVector,4)){
    if(part>=layout[3]||!def(layout[2]).is(SpvOpTypeFloat,3)||def(layout[2])[2]!=32)return {};
    offset+=4*part;type=layout[2];
   }else if(layout.is(SpvOpTypeArray,4)){
    const auto stride=decoration(type,SpvDecorationArrayStride);
    if(!stride||part>=literal(layout[3]))return {};
    offset+=uint64_t(*stride)*part;type=layout[2];
   }else return {};
   if(offset>UINT32_MAX)return {};
  }
  if(offset%4||!def(type).is(SpvOpTypeFloat,3)||def(type)[2]!=32)return {};
  return uint32_t(offset);
 }
 bool threshold(const Field& field)const{
  const auto block=descriptor(field.slot,SpvStorageClassUniform);
  if(!block||field.slot.element)return false;
  std::set<uint32_t> loads,inputs;
  for(size_t i=begin+1;i<end;++i){
   const auto& x=instructions[i];const auto op=opcode(x);
   if(op==SpvOpLoad&&definitions.count(x[3])){
    const auto& ptr=def(x[3]);
    if(fieldOffset(x[3],block)==field.byte){loads.insert(x[2]);continue;}
    const auto origin=opcode(ptr)==SpvOpAccessChain||opcode(ptr)==SpvOpInBoundsAccessChain?ptr[3]:x[3];
    if(definitions.count(origin)&&opcode(def(origin))==SpvOpVariable&&def(origin)[3]==SpvStorageClassInput)inputs.insert(x[2]);
   }
   if(op!=SpvOpFOrdLessThan&&op!=SpvOpFOrdLessThanEqual&&op!=SpvOpFOrdGreaterThan&&op!=SpvOpFOrdGreaterThanEqual)continue;
   if(!unconditional(i)||!outputs(x[2]))continue;
   for(unsigned operand:{3u,4u}){
    if(!loads.count(x[operand]))continue;
    for(auto source:inputs)if(reaches(x[7-operand],source))return true;
   }
  }
  return false;
 }
 bool sampled(const vkcap::ResourceSlot& slot)const{
  const auto variable=descriptor(slot,SpvStorageClassUniformConstant);
  if(!variable)return false;
  const auto& ptr=def(def(variable)[1]);
  if(!ptr.is(SpvOpTypePointer,4))return false;
  const auto& type=def(ptr[3]);
  const bool array=type.is(SpvOpTypeArray,4);
  if(array?slot.element>=literal(type[3]):slot.element!=0)return false;
  const auto& object=array?def(type[2]):type;
  const auto& image=object.is(SpvOpTypeSampledImage,3)?def(object[2]):object;
  // No implicit atlas, 2D array, multisampled, or depth comparisons.
  if(opcode(image)!=SpvOpTypeImage||image[3]!=SpvDim2D||image[4]||image[5]||image[6]||image[7]!=1)return false;
  for(size_t i=begin+1;i<end;++i){
   const auto& x=instructions[i];
   if((opcode(x)!=SpvOpImageSampleImplicitLod&&opcode(x)!=SpvOpImageSampleExplicitLod)||
      !unconditional(i)||!outputs(x[2]))continue;
   const auto& sampled=def(x[3]);
   const auto& load=sampled.is(SpvOpSampledImage,5)?def(sampled[3]):sampled;
   if(opcode(load)!=SpvOpLoad)continue;
   if(!array){if(load[3]==variable)return true;continue;}
   const auto& path=def(load[3]);
   if((path.is(SpvOpAccessChain,5)||path.is(SpvOpInBoundsAccessChain,5))&&
      path[3]==variable&&literal(path[4])==slot.element)return true;
  }
  return false;
 }
};
inline bool verified(const Fragment& mapping,const std::vector<uint32_t>& code,std::string_view entry,uint32_t hash){
 if(!mapping.module.matches(code,entry,hash))return false;
 try{
  Flow flow(code,entry,SpvExecutionModelFragment);
  for(const auto& sample:mapping.textures)if(!flow.sampled(sample.slot))return false;
  for(const auto& field:mapping.fields)if(!flow.threshold(field))return false;
  return !mapping.textures.empty()||!mapping.fields.empty();
 }catch(const std::exception&){return false;}
}
}
