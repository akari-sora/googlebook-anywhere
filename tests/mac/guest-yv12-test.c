#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>
#include <android/hardware_buffer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spv.h"
#define OK(x) do{VkResult r_=(x);if(r_){printf("FAIL %s = %d\n",#x,r_);return 1;}}while(0)
static uint32_t pick(VkPhysicalDevice pd,uint32_t bits,VkMemoryPropertyFlags f){VkPhysicalDeviceMemoryProperties m;vkGetPhysicalDeviceMemoryProperties(pd,&m);
 for(uint32_t i=0;i<m.memoryTypeCount;i++)if((bits>>i&1)&&(m.memoryTypes[i].propertyFlags&f)==f)return i;return 0;}
// guest-yv12-test [WIDTH HEIGHT]: one YV12 buffer of that size (2304x1208 if none), sampled through Vulkan in its four quadrants.
// A third word locks all but the last two rows, as a decoder does with a cropped picture.
int main(int argc,char**argv){
 int W=argc>2?atoi(argv[1]):2304,H=argc>2?atoi(argv[2]):1208;
 if(W<2||H<2||W&1||H&1){puts("FAIL size: even width and height, at least 2");return 1;}
 printf("size %dx%d\n",W,H);
 AHardwareBuffer_Desc d={.width=W,.height=H,.layers=1,.format=0x32315659,.usage=AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN|AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE};
 AHardwareBuffer*b;if(AHardwareBuffer_allocate(&d,&b)){puts("FAIL allocate");return 1;}
 ARect most={0,0,W,H-2};AHardwareBuffer_Planes p;if(AHardwareBuffer_lockPlanes(b,AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN,-1,argc>3?&most:NULL,&p)){puts("FAIL lock");return 1;}
 printf("planes=%u pitch %u %u %u\n",p.planeCount,p.planes[0].rowStride,p.planes[1].rowStride,p.planes[2].rowStride);
 /* lockPlanes order: Y, Cb, Cr.  quadrants: red green blue white */
 int Y[4]={81,145,41,235},U[4]={90,54,240,128},V[4]={240,34,110,128};
 for(int y=0;y<(argc>3?H-2:H);y++)for(int x=0;x<W;x++){int q=(y>=H/2)*2+(x>=W/2);
  ((uint8_t*)p.planes[0].data)[y*p.planes[0].rowStride+x]=Y[q];
  if(!(x&1)&&!(y&1)){((uint8_t*)p.planes[1].data)[y/2*p.planes[1].rowStride+x/2*p.planes[1].pixelStride]=U[q];
   ((uint8_t*)p.planes[2].data)[y/2*p.planes[2].rowStride+x/2*p.planes[2].pixelStride]=V[q];}}
 AHardwareBuffer_unlock(b,NULL);
 VkApplicationInfo ai={VK_STRUCTURE_TYPE_APPLICATION_INFO,.apiVersion=VK_API_VERSION_1_1};
 VkInstanceCreateInfo ic={VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&ai};VkInstance in;OK(vkCreateInstance(&ic,0,&in));
 uint32_t n=1;VkPhysicalDevice pd;vkEnumeratePhysicalDevices(in,&n,&pd);
 const char*ext[]={"VK_ANDROID_external_memory_android_hardware_buffer","VK_EXT_queue_family_foreign"};float pr=1;
 VkDeviceQueueCreateInfo qc={VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueCount=1,.pQueuePriorities=&pr};
 VkPhysicalDeviceSamplerYcbcrConversionFeatures yf={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES,.samplerYcbcrConversion=1};
 VkDeviceCreateInfo dc={VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,&yf,.queueCreateInfoCount=1,.pQueueCreateInfos=&qc,.enabledExtensionCount=2,.ppEnabledExtensionNames=ext};
 VkDevice v;OK(vkCreateDevice(pd,&dc,0,&v));VkQueue q;vkGetDeviceQueue(v,0,0,&q);
 VkAndroidHardwareBufferFormatPropertiesANDROID fp={VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
 VkAndroidHardwareBufferPropertiesANDROID bp={VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,&fp};
 PFN_vkGetAndroidHardwareBufferPropertiesANDROID get=(void*)vkGetDeviceProcAddr(v,"vkGetAndroidHardwareBufferPropertiesANDROID");
 OK(get(v,b,&bp));
 printf("format=%d external=%llu model=%d range=%d size=%llu\n",fp.format,(unsigned long long)fp.externalFormat,fp.suggestedYcbcrModel,fp.suggestedYcbcrRange,(unsigned long long)bp.allocationSize);
 VkExternalFormatANDROID ef={VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID,.externalFormat=fp.externalFormat};
 VkSamplerYcbcrConversionCreateInfo cc={VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_CREATE_INFO,&ef,.format=VK_FORMAT_UNDEFINED,.ycbcrModel=fp.suggestedYcbcrModel,.ycbcrRange=fp.suggestedYcbcrRange,
  .components=fp.samplerYcbcrConversionComponents,.xChromaOffset=fp.suggestedXChromaOffset,.yChromaOffset=fp.suggestedYChromaOffset,.chromaFilter=VK_FILTER_NEAREST};
 VkSamplerYcbcrConversion conv;OK(vkCreateSamplerYcbcrConversion(v,&cc,0,&conv));
 VkSamplerYcbcrConversionInfo ci={VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO,.conversion=conv};
 VkSamplerCreateInfo sc={VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,&ci,.addressModeU=2,.addressModeV=2,.addressModeW=2};VkSampler s;OK(vkCreateSampler(v,&sc,0,&s));
 VkExternalMemoryImageCreateInfo em={VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,&ef,VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID};
 VkImageCreateInfo im={VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,&em,.imageType=VK_IMAGE_TYPE_2D,.extent={W,H,1},.mipLevels=1,.arrayLayers=1,.samples=1,.usage=VK_IMAGE_USAGE_SAMPLED_BIT};
 VkImage img;OK(vkCreateImage(v,&im,0,&img));
 VkImportAndroidHardwareBufferInfoANDROID hi={VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,.buffer=b};
 VkMemoryDedicatedAllocateInfo di={VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,&hi,.image=img};
 VkMemoryAllocateInfo ma={VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,&di,bp.allocationSize,pick(pd,bp.memoryTypeBits,0)};VkDeviceMemory m;OK(vkAllocateMemory(v,&ma,0,&m));OK(vkBindImageMemory(v,img,m,0));
 VkImageViewCreateInfo vc={VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,&ci,.image=img,.viewType=VK_IMAGE_VIEW_TYPE_2D,.subresourceRange={1,0,1,0,1}};VkImageView view;OK(vkCreateImageView(v,&vc,0,&view));
 VkBufferCreateInfo bc={VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=64,.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};VkBuffer out;OK(vkCreateBuffer(v,&bc,0,&out));
 VkMemoryRequirements mr;vkGetBufferMemoryRequirements(v,out,&mr);VkMemoryAllocateInfo oa={VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,0,mr.size,pick(pd,mr.memoryTypeBits,6)};VkDeviceMemory om;OK(vkAllocateMemory(v,&oa,0,&om));vkBindBufferMemory(v,out,om,0);
 VkDescriptorSetLayoutBinding bd[2]={{0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,32,&s},{1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,32,0}};
 VkDescriptorSetLayoutCreateInfo lc={VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.bindingCount=2,.pBindings=bd};VkDescriptorSetLayout sl;OK(vkCreateDescriptorSetLayout(v,&lc,0,&sl));
 VkPipelineLayoutCreateInfo pl={VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.setLayoutCount=1,.pSetLayouts=&sl};VkPipelineLayout layout;OK(vkCreatePipelineLayout(v,&pl,0,&layout));
 VkShaderModuleCreateInfo mc={VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=sizeof spv,.pCode=spv};VkShaderModule mod;OK(vkCreateShaderModule(v,&mc,0,&mod));
 VkComputePipelineCreateInfo pc={VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,0,0,32,mod,"main"},.layout=layout};VkPipeline pipe;OK(vkCreateComputePipelines(v,0,1,&pc,0,&pipe));
 VkDescriptorPoolSize ps[2]={{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,8},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1}};VkDescriptorPoolCreateInfo dp={VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,.maxSets=1,.poolSizeCount=2,.pPoolSizes=ps};VkDescriptorPool pool;OK(vkCreateDescriptorPool(v,&dp,0,&pool));
 VkDescriptorSetAllocateInfo sa={VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,.descriptorPool=pool,.descriptorSetCount=1,.pSetLayouts=&sl};VkDescriptorSet set;OK(vkAllocateDescriptorSets(v,&sa,&set));
 VkDescriptorImageInfo ii={s,view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};VkDescriptorBufferInfo bi={out,0,64};
 VkWriteDescriptorSet w[2]={{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,0,set,0,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&ii},{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,0,set,1,0,1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,0,&bi}};vkUpdateDescriptorSets(v,2,w,0,0);
 VkCommandPoolCreateInfo cp={VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};VkCommandPool cpool;OK(vkCreateCommandPool(v,&cp,0,&cpool));
 VkCommandBufferAllocateInfo ca={VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,0,cpool,0,1};VkCommandBuffer c;OK(vkAllocateCommandBuffers(v,&ca,&c));
 VkCommandBufferBeginInfo cb={VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};vkBeginCommandBuffer(c,&cb);
 VkImageMemoryBarrier br={VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,0,0,VK_ACCESS_SHADER_READ_BIT,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_QUEUE_FAMILY_FOREIGN_EXT,0,img,{1,0,1,0,1}};
 vkCmdPipelineBarrier(c,1,0x800,0,0,0,0,0,1,&br);
 vkCmdBindPipeline(c,1,pipe);vkCmdBindDescriptorSets(c,1,layout,0,1,&set,0,0);vkCmdDispatch(c,1,1,1);vkEndCommandBuffer(c);
 VkSubmitInfo si={VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&c};OK(vkQueueSubmit(q,1,&si,0));OK(vkQueueWaitIdle(q));
 float*r;OK(vkMapMemory(v,om,0,64,0,(void**)&r));
 int want[4][3]={{1,0,0},{0,1,0},{0,0,1},{1,1,1}},good=1;const char*nm[4]={"red","green","blue","white"};
 for(int i=0;i<4;i++){printf("%-5s got %.2f %.2f %.2f\n",nm[i],r[i*4],r[i*4+1],r[i*4+2]);for(int k=0;k<3;k++){float e=r[i*4+k]-want[i][k];if(e<-.08f||e>.08f)good=0;}}
 puts(good?"YV12_SAMPLING PASS":"YV12_SAMPLING FAIL");return !good;}
