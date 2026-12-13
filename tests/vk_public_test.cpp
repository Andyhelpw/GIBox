// Actual offscreen Vulkan commands. Only presentation is simulated, after the
// queue submission. Fixture aliases point at generated shaders, never the APK.
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
extern "C" int DobbyCodePatch(void*,uint8_t*,uint32_t){return -1;}
#include "../app/src/main/cpp/vk_hook.cpp"

namespace {
constexpr unsigned extent=32;
void check(::VkResult status){
 if(status!=VK_SUCCESS){std::cerr<<"Vulkan result "<<status<<std::endl;std::abort();}
}
struct Pixel {float r,g,b,a;};
struct Buffer {VkBuffer value{};VkDeviceMemory memory{};void* map=nullptr;};
struct Image {VkImage value{};VkDeviceMemory memory{};VkImageView view{};};
struct Trial {
 std::string root;
 VkInstance instance{};VkPhysicalDevice physical{};VkPhysicalDeviceProperties properties{};
 VkDevice device{};VkQueue queue{};unsigned family=0;
 VkPhysicalDeviceMemoryProperties memory{};
 VkCommandPool pool{};VkCommandBuffer cb{};VkFence fence{};
 VkDescriptorPool descriptors{};VkDescriptorSetLayout setLayout{};VkPipelineLayout layout{};
 VkSampler sampler{};VkFramebuffer fb{};VkRenderPass pass{};
 VkRect2D area{{0,0},{extent,extent}};
 Image target{};
 Buffer staging{},readback{};
 std::array<Image,11> images{};
 std::array<VkDescriptorSet,11> sets{};
 Buffer constants{},transfer{};
 unsigned stride=256;
 void bindUniform(Buffer& source){
  for(auto set:sets){
   const VkDescriptorBufferInfo range{source.value,stride,48};
   const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,7,0,1,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
                                    nullptr,&range,nullptr};
   tintOnUpdateDescriptorSets(device,1,&write,0,nullptr);
  }
 }
 void value(unsigned index,float ratio){
  std::memcpy(static_cast<uint8_t*>(constants.map)+stride*(1+index)+36,&ratio,4);
 }
 std::vector<VkPipeline> pipelines;
 TintDevice& live(){return tintState().devices.at(device);}
 uint32_t memoryType(const VkMemoryRequirements& req,VkMemoryPropertyFlags want)const{
  for(uint32_t i=0;i<memory.memoryTypeCount;++i)
   if((req.memoryTypeBits&(1u<<i))&&(memory.memoryTypes[i].propertyFlags&want)==want)return i;
  throw std::runtime_error("No matching memory type");
 }
 Buffer buffer(size_t bytes,VkBufferUsageFlags use){
  Buffer b;
  const ::VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,nullptr,0,bytes,use,VK_SHARING_MODE_EXCLUSIVE,0,nullptr};
  check(vkCreateBuffer(device,&ci,nullptr,&b.value));
  VkMemoryRequirements req{};vkGetBufferMemoryRequirements(device,b.value,&req);
  const VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,nullptr,req.size,
   memoryType(req,VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)};
  check(vkAllocateMemory(device,&ai,nullptr,&b.memory));check(vkBindBufferMemory(device,b.value,b.memory,0));
  check(vkMapMemory(device,b.memory,0,bytes,0,&b.map));
  T().created(gpuHandle(b.value),bytes,use);T().bound(gpuHandle(b.value),gpuHandle(b.memory),0);
  T().mapped(gpuHandle(b.memory),0,bytes,b.map);
  return b;
 }
 void drop(Buffer& b){
  T().unmapped(gpuHandle(b.memory));T().destroyed(gpuHandle(b.value));
  vkUnmapMemory(device,b.memory);vkDestroyBuffer(device,b.value,nullptr);vkFreeMemory(device,b.memory,nullptr);
 }
 Image image(VkFormat format,uint32_t width,VkImageUsageFlags use){
  Image i;
  const VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,nullptr,0,VK_IMAGE_TYPE_2D,format,
   {width,width,1},1,1,VK_SAMPLE_COUNT_1_BIT,VK_IMAGE_TILING_OPTIMAL,use,VK_SHARING_MODE_EXCLUSIVE,0,nullptr,VK_IMAGE_LAYOUT_UNDEFINED};
  check(vkCreateImage(device,&ci,nullptr,&i.value));
  VkMemoryRequirements req{};vkGetImageMemoryRequirements(device,i.value,&req);
  const VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,nullptr,req.size,memoryType(req,0)};
  check(vkAllocateMemory(device,&ai,nullptr,&i.memory));check(vkBindImageMemory(device,i.value,i.memory,0));
  T().imageCreated(gpuHandle(i.value),width,width,1,1,1,1,format==VK_FORMAT_R8G8B8A8_UNORM?4:16,format,2,1,1,use);
  const VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,nullptr,0,i.value,VK_IMAGE_VIEW_TYPE_2D,
    format,{},{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
  check(tintOnCreateImageView(device,&vi,nullptr,&i.view));return i;
 }
 void drop(Image& i){
  tintOnDestroyImageView(device,i.view,nullptr);
  T().imageDestroyed(gpuHandle(i.value));vkDestroyImage(device,i.value,nullptr);vkFreeMemory(device,i.memory,nullptr);
 }
 VkShaderModule module(const std::string& name){
  auto bytes=ms::read(root+"/"+name+".spv");
  const VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,nullptr,0,bytes.size(),
                                     reinterpret_cast<const uint32_t*>(bytes.data())};
  VkShaderModule result{};check(tintOnCreateShaderModule(device,&ci,nullptr,&result));return result;
 }
 VkPipeline pipeline(const std::string& name,const std::string& vertex="quad.vert"){
  auto vert=module(vertex),frag=module(name);
  VkPipelineShaderStageCreateInfo stages[]={
   {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_VERTEX_BIT,vert,"main",nullptr},
   {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_FRAGMENT_BIT,frag,"main",nullptr}};
  VkPipelineVertexInputStateCreateInfo vi{};vi.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
  VkPipelineInputAssemblyStateCreateInfo ia{};ia.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
  ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkViewport vp{0,0,extent,extent,0,1};
  VkPipelineViewportStateCreateInfo vs{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,nullptr,0,1,&vp,1,&area};
  VkPipelineRasterizationStateCreateInfo rs{};rs.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;rs.lineWidth=1;
  VkPipelineMultisampleStateCreateInfo msaa{};msaa.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
  msaa.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState blend{};blend.colorWriteMask=15;
  VkPipelineColorBlendStateCreateInfo cs{};cs.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  cs.attachmentCount=1;cs.pAttachments=&blend;
  VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,nullptr,0,2,stages,&vi,&ia,nullptr,
     &vs,&rs,&msaa,nullptr,&cs,nullptr,layout,pass,0,{},-1};
  VkPipeline result{};check(tintOnCreateGraphicsPipelines(device,{},1,&gp,nullptr,&result));
  tintOnDestroyShaderModule(device,vert,nullptr);tintOnDestroyShaderModule(device,frag,nullptr);
  pipelines.push_back(result);return result;
 }
 void begin(){
  check(vkResetCommandPool(device,pool,0));
  const VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,nullptr,VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,nullptr};
  check(vkBeginCommandBuffer(cb,&bi));T().beginCommands(gpuHandle(cb));tintBegin(cb,bi.flags);
 }
 void send(){
  check(tintOnEndCommandBuffer(cb));
  const VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO,nullptr,0,nullptr,nullptr,1,&cb,0,nullptr};
  check(vkQueueSubmit(queue,1,&si,fence));submittedCommand(queue,cb);
  check(vkWaitForFences(device,1,&fence,VK_TRUE,10000000000ull));check(vkResetFences(device,1,&fence));
 }
 void start(bool fresh=true){
  if(fresh)begin();
  const VkClearValue clear{};
  const VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,nullptr,pass,fb,area,1,&clear};
  vkCmdBeginRenderPass(cb,&info,VK_SUBPASS_CONTENTS_INLINE);
 }
 void draw(VkPipeline shader,unsigned texture,unsigned count=3,unsigned row=0){
  const uint32_t dynamic=stride*row;
  tintOnCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,shader);
  tintOnCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&sets.at(texture),1,&dynamic);
  resourceOnCmdDraw(cb,count,1,0,0);
 }
 const Pixel* finish(){
  vkCmdEndRenderPass(cb);
  const VkBufferImageCopy region{0,0,0,{VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},{},{extent,extent,1}};
  vkCmdCopyImageToBuffer(cb,target.value,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,readback.value,1,&region);
  const VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT};
  vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);
  send();return static_cast<const Pixel*>(readback.map);
 }
 void present(){check(logicOnQueuePresent(queue,nullptr));}
 bool initialize(const std::string& folder){
  root=folder;
  const VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO,nullptr,"GIBox public tests",1,nullptr,0,VK_API_VERSION_1_1};
  const VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,nullptr,0,&app,0,nullptr,0,nullptr};
  if(vkCreateInstance(&ic,nullptr,&instance)!=VK_SUCCESS)return false;
  uint32_t n=0;check(vkEnumeratePhysicalDevices(instance,&n,nullptr));if(!n)return false;
  std::vector<VkPhysicalDevice> devices(n);check(vkEnumeratePhysicalDevices(instance,&n,devices.data()));
  physical=devices.front();vkGetPhysicalDeviceProperties(physical,&properties);vkGetPhysicalDeviceMemoryProperties(physical,&memory);
  std::cout<<"Public Vulkan device "<<properties.deviceName<<std::endl;
  vkGetPhysicalDeviceQueueFamilyProperties(physical,&n,nullptr);
  std::vector<VkQueueFamilyProperties> families(n);vkGetPhysicalDeviceQueueFamilyProperties(physical,&n,families.data());
  while(family<n&&!(families[family].queueFlags&VK_QUEUE_GRAPHICS_BIT))++family;
  if(family==n)return false;
  const float priority=1;
  const VkDeviceQueueCreateInfo qc{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,nullptr,0,family,1,&priority};
  const VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,nullptr,0,1,&qc,0,nullptr,0,nullptr,nullptr};
  check(vkCreateDevice(physical,&dc,nullptr,&device));vkGetDeviceQueue(device,family,0,&queue);
  #define LOAD(F) tint##F=vk##F
  LOAD(CreateImageView);LOAD(DestroyImageView);LOAD(CreateDescriptorSetLayout);LOAD(DestroyDescriptorSetLayout);
  LOAD(CreatePipelineLayout);LOAD(DestroyPipelineLayout);LOAD(AllocateDescriptorSets);LOAD(UpdateDescriptorSets);
  LOAD(CreateShaderModule);LOAD(DestroyShaderModule);LOAD(CreateGraphicsPipelines);LOAD(DestroyPipeline);
  LOAD(CmdBindPipeline);LOAD(CmdBindDescriptorSets);
  #undef LOAD
  #define UP(F) up##F=vk##F
  UP(EndCommandBuffer);UP(CreateBuffer);UP(GetBufferMemoryRequirements);UP(AllocateMemory);UP(BindBufferMemory);UP(MapMemory);
  UP(UnmapMemory);UP(DestroyBuffer);UP(FreeMemory);UP(CmdPipelineBarrier);
  #undef UP
  gpuCreateEvent=vkCreateEvent;gpuDestroyEvent=vkDestroyEvent;gpuGetEventStatus=vkGetEventStatus;
  gpuCmdSetEvent=vkCmdSetEvent;gpuResetEvent=vkResetEvent;
  cmdCopyBuffer=+[](void* raw,uint64_t a,uint64_t b,uint32_t count,const ms::vkcap::Copy* copies){
   vkCmdCopyBuffer(static_cast<VkCommandBuffer>(raw),reinterpret_cast<VkBuffer>(uintptr_t(a)),
                   reinterpret_cast<VkBuffer>(uintptr_t(b)),count,reinterpret_cast<const VkBufferCopy*>(copies));
  };
  gpuDestroyRenderPass=vkDestroyRenderPass;gpuCmdCopyBufferToImage=vkCmdCopyBufferToImage;gpuCmdDraw=vkCmdDraw;
  logicQueuePresent=+[](VkQueue,const VkPresentInfoKHR*){return VK_SUCCESS;};
  auto& t=T();t.enabled=true;t.renderTextures=true;t.hotReload=true;t.probeOnly=true;
  t.allForms=false;ms::vkhook::configureVulkanProbes({});
  ms::vkhook::stageVulkanRegistry(root,{},{});ms::vkhook::publishVulkanRegistry(true,{},{}, "original");
  assert(publicObservers&&texturePrograms.empty()&&sharedSkins.empty());
  auto& dev=tintState().devices[device];dev.upload.queued=true;dev.upload.usedFamily=family;
  dev.upload.memory=memory;dev.trackedBufferWriters=true;
  dev.catalogVersion=t.registryVersion;tintState().queues[queue]={device,family};
  const VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,nullptr,0,family};
  check(vkCreateCommandPool(device,&pc,nullptr,&pool));
  const VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,nullptr,pool,VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
  check(vkAllocateCommandBuffers(device,&ai,&cb));
  dev.unprotectedPools.insert(pool);dev.families[pool]=family;
  tintState().commands.emplace(cb,std::make_pair(device,TintCmd{pool,VK_COMMAND_BUFFER_LEVEL_PRIMARY}));
  const VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,nullptr,0};check(vkCreateFence(device,&fi,nullptr,&fence));
  const VkAttachmentDescription color{0,VK_FORMAT_R32G32B32A32_SFLOAT,VK_SAMPLE_COUNT_1_BIT,VK_ATTACHMENT_LOAD_OP_CLEAR,VK_ATTACHMENT_STORE_OP_STORE,
   VK_ATTACHMENT_LOAD_OP_DONT_CARE,VK_ATTACHMENT_STORE_OP_DONT_CARE,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
  const VkAttachmentReference ref{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  const VkSubpassDescription sub{0,VK_PIPELINE_BIND_POINT_GRAPHICS,0,nullptr,1,&ref,nullptr,nullptr,0,nullptr};
  const VkSubpassDependency deps[]{
   {VK_SUBPASS_EXTERNAL,0,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
    VK_ACCESS_TRANSFER_READ_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,0},
   {0,VK_SUBPASS_EXTERNAL,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT,0}};
  const VkRenderPassCreateInfo rpc{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,nullptr,0,1,&color,1,&sub,2,deps};
  check(vkCreateRenderPass(device,&rpc,nullptr,&pass));
  target=image(color.format,extent,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
  const VkFramebufferCreateInfo fbc{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,nullptr,0,pass,1,&target.view,extent,extent,1};
  check(vkCreateFramebuffer(device,&fbc,nullptr,&fb));
  readback=buffer(extent*extent*sizeof(Pixel),VK_BUFFER_USAGE_TRANSFER_DST_BIT);
  const VkDescriptorSetLayoutBinding binding{5,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,2,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
  const VkDescriptorSetLayoutBinding bindings[]{binding,{7,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}};
  const VkDescriptorSetLayoutCreateInfo sl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,nullptr,0,2,bindings};
  check(tintOnCreateDescriptorSetLayout(device,&sl,nullptr,&setLayout));
  const VkPipelineLayoutCreateInfo lc{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,nullptr,0,1,&setLayout,0,nullptr};
  check(tintOnCreatePipelineLayout(device,&lc,nullptr,&layout));
  const VkDescriptorPoolSize count[]={{binding.descriptorType,unsigned(sets.size())*2},{bindings[1].descriptorType,unsigned(sets.size())}};
  const VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,nullptr,0,unsigned(sets.size()),2,count};
  check(vkCreateDescriptorPool(device,&dp,nullptr,&descriptors));
  VkSamplerCreateInfo sp{};sp.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  check(vkCreateSampler(device,&sp,nullptr,&sampler));
  staging=buffer(images.size()*64,VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
  begin();
  for(unsigned k=0;k<images.size();++k){
   auto& i=images[k];i=image(VK_FORMAT_R8G8B8A8_UNORM,4,VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT);
   std::fill_n(static_cast<uint32_t*>(staging.map)+16*k,16,0xff33ff01u+k);
   VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,0,VK_ACCESS_TRANSFER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,
    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,i.value,{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
   vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
   const VkBufferImageCopy copy{k*64,0,0,{VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},{},{4,4,1}};
   resourceOnCmdCopyBufferToImage(cb,staging.value,i.value,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
   barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
   barrier.oldLayout=barrier.newLayout;barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
   vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
   const VkDescriptorSetAllocateInfo sa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,nullptr,descriptors,1,&setLayout};
   check(tintOnAllocateDescriptorSets(device,&sa,&sets[k]));
   const VkDescriptorImageInfo descriptorsForDraw[]={{sampler,images[0].view,barrier.newLayout},{sampler,i.view,barrier.newLayout}};
   const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,sets[k],5,0,2,binding.descriptorType,
                                   descriptorsForDraw,nullptr,nullptr};
   tintOnUpdateDescriptorSets(device,1,&write,0,nullptr);
  }
  send();
  stride=std::max<uint32_t>(256,properties.limits.minUniformBufferOffsetAlignment);
  constants=buffer(8*stride,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
  T().allocatedCoherent(gpuHandle(constants.memory));
  transfer=buffer(8*stride,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT);
  std::memset(constants.map,0,stride*8);
  bindUniform(constants);
  return true;
 }
 void destroy(){
  vkDestroyFence(device,fence,nullptr);vkDestroyCommandPool(device,pool,nullptr);
  for(auto p:pipelines)tintOnDestroyPipeline(device,p,nullptr);
  vkDestroyFramebuffer(device,fb,nullptr);vkDestroyRenderPass(device,pass,nullptr);
  vkDestroySampler(device,sampler,nullptr);vkDestroyDescriptorPool(device,descriptors,nullptr);
  tintOnDestroyPipelineLayout(device,layout,nullptr);tintOnDestroyDescriptorSetLayout(device,setLayout,nullptr);
  for(auto& i:images)drop(i);
  drop(target);drop(staging);drop(readback);drop(constants);drop(transfer);
  for(auto& page:live().publicSamples.pages)releasePublicPage(device,*page);
  vkDestroyDevice(device,nullptr);vkDestroyInstance(instance,nullptr);
 }
};
void tracking(Trial& gpu){
 std::array<VkPipeline,8> shaders{};
 for(unsigned i=0;i<shaders.size();++i)shaders[i]=gpu.pipeline("sample"+std::to_string(i)+".frag");
 for(const auto& message:T().takeTextureEvents())std::cerr<<message.first<<" "<<message.second<<std::endl;
 std::cout<<"public shader variants "<<publicObservers->fragments.size()<<" captured "<<gpu.live().shaders.originals.size()<<" verified "<<gpu.live().shaders.verifiedFragments.size()<<std::endl;
 assert(gpu.live().shaders.verifiedFragments.size()==7);
 assert(publicObservers->observationScopes.count("global\\tracking"));
 auto engine=publicLogic(gpu.live(),publicObservers);
 migoto::Engine first,second;first.linkPublic(engine);second.linkPublic(engine);
 auto read=[&](const std::string& name){return engine->globals.at("$\\global\\tracking\\"+name).value;};
 auto expect=[&](int state){
  int bits=0;
  for(auto key:{"climbing","gliding","raining","wet","swimming","underwater"})bits=2*bits+(read(key)!=0);
  if(bits!=state)std::cerr<<"tracking frame "<<engine->frameNumber<<" expected="<<state<<" got="<<bits<<std::endl;
  assert(bits==state);
  for(auto* mod:{&first,&second}){
   assert(mod->global("$swimming","global\\tracking")==engine->global("$swimming","global\\tracking"));
   assert(mod->global("$climbing","global\\tracking")->value==bool(bits&32));
  }
  for(auto key:{"underwatercheck","swimmingcheck","wetcheck","statuscheck","raincheck","jumpupiconcheck","dropdowniconcheck"})assert(!read(key));
 };
 unsigned draws=0;
 const auto frame=[&](std::initializer_list<std::pair<unsigned,unsigned>> calls,int state){
  gpu.start();
  for(const auto& [shader,tex]:calls){gpu.draw(shaders.at(shader),tex);++draws;}
  auto data=gpu.finish();
  if(calls.size()){
   const auto [shader,tex]=*(calls.end()-1);
   for(unsigned i=0;i<extent*extent;++i){
    assert(std::abs(data[i].r-(tex+1)/255.f)<1e-5f&&std::abs(data[i].g-(shader+1)/16.f)<1e-5f);
   }
  }else assert(data[0].a==0);
  gpu.present();expect(state);
 };
 constexpr int underwater=1,swim=2,wet=4,rain=8,glide=16,climb=32;
 gpu.present();expect(0); // Upload is not a draw.
 gpu.start();gpu.draw(shaders[0],0);vkCmdEndRenderPass(gpu.cb);check(vkEndCommandBuffer(gpu.cb));
 gpu.present();expect(0); // Recorded and discarded.
 gpu.start();gpu.draw(shaders[0],0,0);gpu.finish();gpu.present();expect(0);
 frame({{7,0},{0,9},{2,8}},0); // Wrong shader, wrong element, wrong sampler pair.
 frame({{0,0}},swim|wet);frame({{6,1}},swim|wet);
 frame({{1,5}},underwater|swim|wet);assert(read("wettimeout")==30);
 for(unsigned i=0;i<30;++i){
  // Frame count, not elapsed seconds, controls the timeout.
  gpu.live().logicEpoch-=std::chrono::milliseconds(i%2==0?750:2);
  frame({{0,4}},i<29?wet:0);assert(read("wettimeout")==29-i);
 }
 frame({{2,6},{0,4}},wet);frame({{3,7},{0,4}},wet);frame({{2,6}},0);
 frame({{4,8}},rain);frame({{5,8},{0,3}},rain|glide);frame({{0,2},{0,3}},climb);
 frame({{0,2}},0);frame({{0,3},{1,5},{4,8}},glide|swim|underwater|wet|rain);
 frame({},0);frame({{0,0},{0,0}},swim|wet);frame({},0);
 // Lose the generation between the command recording and submission. Keep
 // the device object alive for the GPU, but discard its tracker identity.
 gpu.start();gpu.draw(shaders[0],0);
 const auto& firstImage=gpu.images.front();
 T().viewDestroyed(gpuHandle(firstImage.view));
 T().imageView(gpuHandle(firstImage.view),gpuHandle(firstImage.value),0,0);
 assert(gpu.finish()[0].a==1);gpu.present();expect(0);
 std::cout<<"Tracking offscreen PASS: 9 textures, 6 rules, 7 variants, "<<draws
          <<" draws with sampled color and submitted Present state"<<std::endl;
}
void health(Trial& gpu){
 auto bar=gpu.pipeline("bar.frag"),other=gpu.pipeline("unrelated.frag");
 auto& dev=gpu.live();
 auto e=publicLogic(dev,publicObservers);
 auto& samples=dev.publicSamples;
 assert(dev.shaders.verifiedFragments.count(bar)&&!dev.shaders.verifiedFragments.count(other));
 const auto& proof=dev.shaders.verifiedFragments.at(bar)->evidence;
 // Independently verify that the output's red channel alone isn't proof:
 // only a scalar controlling the actual threshold may be used.
 const auto& module=dev.shaders.originals.at(other)->stages[1].module;
 auto wrong=proof;wrong.module.bytes=module->code.size()*4;
 wrong.module.crc32c=*module->capturedHash;
 wrong.module.crc32=ms::crc32(reinterpret_cast<const uint8_t*>(module->code.data()),wrong.module.bytes);
 assert(!customShader::evidence::verified(wrong,module->code,"main",wrong.module.crc32c));
 wrong.fields[0].byte=32;
 assert(customShader::evidence::verified(wrong,module->code,"main",wrong.module.crc32c));
 migoto::Engine mod,also;
 for(auto* app:{&mod,&also}){
  app->linkPublic(e);
  app->load({{"",R"ini(
[CommandListRequest]
$\global\HealthBar\HPActive = 1
)ini"}},true);app->start();
 }
 auto activate=[&](bool active=true,double seconds=2){
  e->setFrameTime(seconds);
  if(active){
   for(auto* app:{&mod,&also}){const auto error=app->observe("CommandListRequest",{},false);if(!error.empty())std::cerr<<error<<std::endl;assert(error.empty());}
  }
  assert(e->global("$hpactive","global\\healthbar")->value==active);
 };
 const auto read=[&](const char* name){return e->global(name,"global\\healthbar")->value;};
 const auto expect=[&](float value,float total){
  gpu.present();
  if(std::abs(read("$health")-value)>1e-5||read("$total")!=total){
   std::cerr<<"health frame "<<e->frameNumber<<" HP="<<read("$health")<<" expected="<<value
            <<" total="<<read("$total")<<" expected="<<total<<" status="<<samples.status<<std::endl;
   for(auto& x:T().takeTextureEvents())std::cerr<<x.first<<" "<<x.second<<std::endl;
  }
  assert(std::abs(read("$health")-value)<=1e-5&&read("$total")==total);
  assert(read("$barcount")==0&&read("$hpactive")==0&&read("$bondoflifeactive")==0);
  assert(also.global("$health","global\\healthbar")==mod.global("$health","global\\healthbar"));
 };
 auto fill=[&](float ratio){
  gpu.value(0,0.875f);gpu.value(1,ratio);
  gpu.start();gpu.draw(other,9);gpu.draw(bar,9);gpu.draw(bar,9,3,1);
  const auto* pixels=gpu.finish();
  for(unsigned i=0;i<extent*extent;++i){
   assert(std::abs(pixels[i].r-ratio)<=1e-5f);
   assert(pixels[i].g==float(((i%extent)+0.5f)/extent<=ratio));
  }
 };
 activate(false);gpu.start();gpu.draw(other,10);gpu.finish();
 assert(!read("$bondoflifeactive"));expect(-1,0);
 activate(false);fill(.75f);expect(-1,2);assert(!samples.transfers);
 activate(true,1);fill(.5f);expect(-1,2); // Original UpdateRate expression is false.
 for(float ratio:{0.f,.25f,.5f,.75f,1.f}){
  activate();fill(ratio);expect(ratio,2);
 }
 assert(samples.transfers==0&&samples.accepted==5);
 // Previous total = 2, now a third bar. A changing roster cannot publish
 // the previous active index. Next frame has an extra bar after the player.
 for(unsigned i=0;i<2;++i){
  activate();gpu.value(0,.125f);gpu.value(1,.625f);gpu.value(2,.25f);
  gpu.start();gpu.draw(gpu.pipelines.front(),10); // TextureOverrideBondOfLifeIcon
  for(unsigned row=0;row<3;++row)gpu.draw(bar,9,3,row);
  gpu.finish();assert(read("$bondoflifeactive")==1);expect(i?.625f:1.f,3);
 }
 activate();fill(.75f);expect(.625f,2);
 activate();fill(.75f);expect(.75f,2);
 // Copy the UBO from coherent staging memory and use the exact dynamic view.
 gpu.bindUniform(gpu.transfer);gpu.value(1,.375f);
 activate();gpu.begin();
 const ms::vkcap::Copy region{0,0,gpu.stride*8};
 onCmdCopyBuffer(gpu.cb,gpuHandle(gpu.constants.value),gpuHandle(gpu.transfer.value),1,&region);
 const VkMemoryBarrier visible{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_UNIFORM_READ_BIT};
 vkCmdPipelineBarrier(gpu.cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,1,&visible,0,nullptr,0,nullptr);
 gpu.start(false);gpu.draw(bar,9);gpu.draw(bar,9,3,1);
 assert(gpu.finish()[0].r==.375f);expect(.375f,2);assert(!samples.transfers);
 // A fresh recording has no CPU write provenance. The transfer destination
 // remains mapped to catch any accidental read through the old host pointer.
 activate(false);gpu.start();gpu.draw(bar,9);gpu.draw(bar,9,3,1);
 gpu.finish();expect(.375f,2);assert(!samples.transfers&&samples.pages.empty());
 const float fraction=.8125f;
 gpu.begin();
 vkCmdUpdateBuffer(gpu.cb,gpu.transfer.value,gpu.stride*2+36,4,&fraction);
 T().updated(gpuHandle(gpu.cb),gpuHandle(gpu.transfer.value),gpu.stride*2+36,4,&fraction);
 vkCmdPipelineBarrier(gpu.cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,1,&visible,0,nullptr,0,nullptr);
 gpu.send();
 activate();gpu.start();gpu.draw(bar,9);gpu.draw(bar,9,3,1);
 assert(gpu.finish()[0].r==fraction);expect(fraction,2);
 assert(samples.transfers==2&&samples.pages.size()==1);
 // Invalidate before Present. No later frame may receive this sample.
 const auto before=samples.accepted;
 activate();gpu.start();gpu.draw(bar,9);gpu.draw(bar,9,3,1);
 gpu.finish();gpu.bindUniform(gpu.constants);expect(fraction,2);
 assert(before==samples.accepted&&samples.pending.empty()&&samples.pages.size()==1);
 activate(false);fill(.125f);expect(fraction,2);
 std::cout<<"HealthBar offscreen PASS: 5 ratios, dynamic offsets, changed order, extra bars, copies, CPU and GPU; samples="
          <<samples.accepted<<" rejected="<<samples.rejected<<" transfers="<<samples.transfers<<" bytes="<<4*samples.transfers<<std::endl;
}
}
int main(int argc,char** argv){
 assert(argc==2);Trial gpu;
 if(!gpu.initialize(argv[1]))return 77;
 tracking(gpu);
 health(gpu);
 gpu.destroy();
}
