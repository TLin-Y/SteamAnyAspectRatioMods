#import <Foundation/Foundation.h>
#import <Python/Python.h>
#import "PythonRunner.h"

static NSString *failure(NSString *step) {
    return [NSString stringWithFormat:@"Python failed at %@", step];
}

NSString *AARCallPython(NSString *module, NSString *function, NSString *argument) {
    NSString *resources = NSBundle.mainBundle.resourcePath;
    NSString *home = [resources stringByAppendingPathComponent:@"python"];
    NSString *app = [resources stringByAppendingPathComponent:@"app"];
    setenv("SSL_CERT_FILE", [[resources stringByAppendingPathComponent:@"cacert.pem"] UTF8String], 1);

    if (!Py_IsInitialized()) {
        PyPreConfig preconfig;
        PyPreConfig_InitIsolatedConfig(&preconfig);
        preconfig.utf8_mode = 1;
        if (PyStatus_Exception(Py_PreInitialize(&preconfig))) return failure(@"pre-initialize");

        PyConfig config;
        PyConfig_InitIsolatedConfig(&config);
        config.use_system_logger = 1;
        config.write_bytecode = 0;
        wchar_t *wide = Py_DecodeLocale(home.UTF8String, NULL);
        PyStatus status = PyConfig_SetString(&config, &config.home, wide);
        PyMem_RawFree(wide);
        if (!PyStatus_Exception(status)) status = Py_InitializeFromConfig(&config);
        PyConfig_Clear(&config);
        if (PyStatus_Exception(status)) {
            return failure([NSString stringWithFormat:@"initialize: %s %s", status.func ?: "", status.err_msg ?: ""]);
        }
        // Not via config.module_search_paths: setting those breaks startup.
        PyObject *path = PySys_GetObject("path");
        PyObject *appPath = PyUnicode_FromString(app.UTF8String);
        if (!path || !appPath || PyList_Insert(path, 0, appPath) != 0) return failure(@"sys.path");
        Py_DECREF(appPath);
        PyEval_SaveThread();
    }

    PyGILState_STATE gil = PyGILState_Ensure();
    NSString *result = nil;
    PyObject *imported = PyImport_ImportModule(module.UTF8String);
    PyObject *value = NULL;
    if (imported) value = PyObject_CallMethod(imported, function.UTF8String, "s", argument.UTF8String);
    if (value && PyUnicode_Check(value)) {
        result = [NSString stringWithUTF8String:PyUnicode_AsUTF8(value)];
    } else {
        PyObject *type, *error, *trace;
        PyErr_Fetch(&type, &error, &trace);
        PyObject *text = error ? PyObject_Repr(error) : NULL;
        result = [NSString stringWithFormat:@"Python error: %s", text ? PyUnicode_AsUTF8(text) : "unknown"];
        Py_XDECREF(text); Py_XDECREF(type); Py_XDECREF(error); Py_XDECREF(trace);
    }
    Py_XDECREF(value);
    Py_XDECREF(imported);
    PyGILState_Release(gil);
    return result;
}
