typedef struct MonoAssembly MonoAssembly;
typedef struct MonoImage MonoImage;
typedef struct MonoDomain MonoDomain;
typedef struct MonoClass MonoClass;
typedef struct MonoMethod MonoMethod;
typedef struct MonoObject MonoObject;

__attribute__((weak)) extern void mono_install_assembly_load_hook(void (*hook)(MonoAssembly *, void *), void *user_data);
__attribute__((weak)) extern MonoImage *mono_assembly_get_image(MonoAssembly *assembly);
__attribute__((weak)) extern const char *mono_image_get_filename(MonoImage *image);
__attribute__((weak)) extern MonoDomain *mono_domain_get(void);
__attribute__((weak)) extern void mono_thread_create(MonoDomain *domain, void (*func)(void *), void *arg);
__attribute__((weak)) extern MonoAssembly *mono_domain_assembly_open(MonoDomain *domain, const char *name);
__attribute__((weak)) extern MonoClass *mono_class_from_name(MonoImage *image, const char *name_space, const char *name);
__attribute__((weak)) extern MonoMethod *mono_class_get_method_from_name(MonoClass *klass, const char *name, int param_count);
__attribute__((weak)) extern MonoObject *mono_runtime_invoke(MonoMethod *method, void *obj, void **params, MonoObject **exc);

static int started;

static int is_game_executable(const char *path)
{
    int n = 0;
    if (!path) return 0;
    while (path[n]) n++;
    return n > 4 && path[n - 4] == '.' && (path[n - 3] | 32) == 'e' && (path[n - 2] | 32) == 'x' && (path[n - 1] | 32) == 'e';
}

static void start_loader(void *unused)
{
    MonoAssembly *loader = mono_domain_assembly_open(mono_domain_get(), "AARLoader.dll");
    MonoClass *type = loader ? mono_class_from_name(mono_assembly_get_image(loader), "", "AARLoader") : 0;
    MonoMethod *init = type ? mono_class_get_method_from_name(type, "Init", 0) : 0;
    MonoObject *exception = 0;
    (void)unused;
    if (init) mono_runtime_invoke(init, 0, 0, &exception);
}

static void on_assembly_load(MonoAssembly *assembly, void *unused)
{
    (void)unused;
    if (started || !is_game_executable(mono_image_get_filename(mono_assembly_get_image(assembly)))) return;
    started = 1;
    mono_thread_create(mono_domain_get(), start_loader, 0);
}

__attribute__((constructor)) static void install_hook(void)
{
    if (mono_install_assembly_load_hook && mono_thread_create && mono_image_get_filename) mono_install_assembly_load_hook(on_assembly_load, 0);
}
