// Metadata scans for diagnostics. Kept out of il2cpp.cc so a binary that never scans does not import these calls.

#include <il2cpp/il2cpp.h>

#include <string>
#include <ostream>

namespace il2cpp
{
std::vector<Il2CppClass*> AllClasses()
{
  std::vector<Il2CppClass*> classes;
  auto*                     domain     = il2cpp_domain_get();
  size_t                    count      = 0;
  const auto**              assemblies = domain ? il2cpp_domain_get_assemblies(domain, &count) : nullptr;
  for (size_t i = 0; assemblies && i < count; ++i) {
    const auto* image = il2cpp_assembly_get_image(assemblies[i]);
    if (!image)
      continue;
    const auto classes_in_image = il2cpp_image_get_class_count(image);
    for (size_t j = 0; j < classes_in_image; ++j)
      if (const auto* klass = il2cpp_image_get_class(image, j))
        classes.push_back(const_cast<Il2CppClass*>(klass));
  }
  return classes;
}

namespace
{
std::string TypeName(const Il2CppType* type)
{
  if (!type)
    return "<unknown>";
  char* name = il2cpp_type_get_name(type);
  if (!name)
    return "<unknown>";
  std::string result{name};
  il2cpp_free(name);
  return result;
}

void (*enter_callback)(const MethodInfo*) = nullptr;
void (*leave_callback)(const MethodInfo*) = nullptr;
void ProfilerEnter(Il2CppProfiler*, const MethodInfo* method)
{
  if (enter_callback)
    enter_callback(method);
}
void ProfilerLeave(Il2CppProfiler*, const MethodInfo* method)
{
  if (leave_callback)
    leave_callback(method);
}

// The runtime treats the profiler pointer as an opaque identity and only passes it back to callbacks.
int profiler_token;
} // namespace

void DumpMetadata(std::ostream& output)
{
  const auto classes = AllClasses();
  output << "Loaded IL2CPP metadata: " << classes.size() << " classes\n";
  for (auto* klass : classes) {
    auto* image = il2cpp_class_get_image(klass);
    output << "\n[" << (image && il2cpp_image_get_name(image) ? il2cpp_image_get_name(image) : "<unknown>") << "] ";
    const auto* namespaze = il2cpp_class_get_namespace(klass);
    if (namespaze && *namespaze)
      output << namespaze << "::";
    output << (il2cpp_class_get_name(klass) ? il2cpp_class_get_name(klass) : "<unknown>") << "\n";

    void* iterator = nullptr;
    while (const auto* method = il2cpp_class_get_methods(klass, &iterator)) {
      output << "  " << TypeName(il2cpp_method_get_return_type(method)) << ' '
             << (il2cpp_method_get_name(method) ? il2cpp_method_get_name(method) : "<unknown>") << '(';
      const auto count = il2cpp_method_get_param_count(method);
      for (uint32_t i = 0; i < count; ++i) {
        if (i)
          output << ", ";
        output << TypeName(il2cpp_method_get_param(method, i));
        if (const auto* param = il2cpp_method_get_param_name(method, i))
          output << ' ' << param;
      }
      output << ")\n";
    }
  }
}

std::string MethodName(const MethodInfo* method)
{
  if (!method)
    return "<unknown>::<unknown>";
  auto* klass = il2cpp_method_get_class(method);
  auto* image = klass ? il2cpp_class_get_image(klass) : nullptr;
  const auto* namespaze = klass ? il2cpp_class_get_namespace(klass) : nullptr;
  const auto* class_name = klass ? il2cpp_class_get_name(klass) : nullptr;
  const auto* method_name = il2cpp_method_get_name(method);
  std::string result;
  if (image && il2cpp_image_get_name(image))
    result = std::string(il2cpp_image_get_name(image)) + "!";
  if (namespaze && *namespaze)
    result += std::string(namespaze) + "::";
  result += class_name ? class_name : "<unknown>";
  result += ".";
  result += method_name ? method_name : "<unknown>";
  return result;
}

void InstallProfiler(void (*enter)(const MethodInfo*), void (*leave)(const MethodInfo*))
{
  enter_callback = enter;
  leave_callback = leave;
  il2cpp_profiler_install(reinterpret_cast<Il2CppProfiler*>(&profiler_token), nullptr);
  il2cpp_profiler_install_enter_leave(ProfilerEnter, ProfilerLeave);
}

void SetProfilerEnabled(bool enabled)
{
  il2cpp_profiler_set_events(enabled ? IL2CPP_PROFILE_ENTER_LEAVE : IL2CPP_PROFILE_NONE);
}

Il2CppObject* StaticProperty(Il2CppClass* klass, std::string_view name)
{
  if (!klass)
    return nullptr;
  const auto* property = il2cpp_class_get_property_from_name(klass, std::string(name).c_str());
  const auto* getter   = property ? il2cpp_property_get_get_method(const_cast<PropertyInfo*>(property)) : nullptr;
  if (!getter || getter->parameters_count != 0 || !(getter->flags & METHOD_ATTRIBUTE_STATIC))
    return nullptr;
  const auto* returned = il2cpp_class_from_type(getter->return_type);
  if (!returned || il2cpp_class_is_valuetype(returned))
    return nullptr;
  // The runtime runs the class constructor before the getter and hands back any managed exception.
  return detail::InvokeBoxed(getter, nullptr, nullptr);
}
} // namespace il2cpp
