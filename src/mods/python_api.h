#pragma once
#include <cstddef>
#include <cstdint>

// Minimal CPython 3.14 ABI surface loaded dynamically via dlopen / LoadLibraryExW.
// No Python.h headers and no compile-time link dependency required.
struct PyObject;
struct PyThreadState;
struct PyInitConfig;

using PyCFunction = PyObject* (*)(PyObject*, PyObject*);

struct PyMethodDef {
    const char* ml_name;
    PyCFunction ml_meth;
    int ml_flags;
    const char* ml_doc;
};

constexpr int kPyMethVarArgs = 0x0001;

#define AUI_PYTHON_FUNCTIONS(F)                                                        \
    F(PyInitConfig*, PyInitConfig_Create, (void))                                      \
    F(void, PyInitConfig_Free, (PyInitConfig*))                                        \
    F(int, PyInitConfig_SetInt, (PyInitConfig*, const char*, int64_t))                 \
    F(int, PyInitConfig_SetStr, (PyInitConfig*, const char*, const char*))             \
    F(int, Py_InitializeFromInitConfig, (PyInitConfig*))                               \
    F(int, Py_FinalizeEx, (void))                                                      \
    F(int, PyRun_SimpleStringFlags, (const char*, void*))                              \
    F(PyObject*, PyImport_ImportModule, (const char*))                                 \
    F(PyObject*, PyImport_AddModule, (const char*))                                    \
    F(PyObject*, PyObject_GetAttrString, (PyObject*, const char*))                     \
    F(int, PyObject_SetAttrString, (PyObject*, const char*, PyObject*))                \
    F(PyObject*, PyObject_CallObject, (PyObject*, PyObject*))                          \
    F(PyObject*, PyObject_Str, (PyObject*))                                            \
    F(int, PyObject_IsTrue, (PyObject*))                                               \
    F(PyObject*, PyUnicode_FromString, (const char*))                                  \
    F(const char*, PyUnicode_AsUTF8, (PyObject*))                                      \
    F(PyObject*, PyLong_FromLongLong, (long long))                                     \
    F(long long, PyLong_AsLongLong, (PyObject*))                                       \
    F(PyObject*, PyFloat_FromDouble, (double))                                         \
    F(double, PyFloat_AsDouble, (PyObject*))                                           \
    F(PyObject*, PyBool_FromLong, (long))                                              \
    F(PyObject*, PyDict_New, (void))                                                   \
    F(int, PyDict_SetItemString, (PyObject*, const char*, PyObject*))                  \
    F(PyObject*, PyDict_GetItemString, (PyObject*, const char*))                       \
    F(PyObject*, PyList_New, (std::ptrdiff_t))                                         \
    F(int, PyList_Append, (PyObject*, PyObject*))                                      \
    F(std::ptrdiff_t, PyTuple_Size, (PyObject*))                                       \
    F(PyObject*, PyTuple_GetItem, (PyObject*, std::ptrdiff_t))                         \
    F(PyObject*, PyTuple_New, (std::ptrdiff_t))                                        \
    F(int, PyTuple_SetItem, (PyObject*, std::ptrdiff_t, PyObject*))                    \
    F(PyObject*, PyCFunction_NewEx, (PyMethodDef*, PyObject*, PyObject*))              \
    F(PyObject*, PyErr_Occurred, (void))                                               \
    F(void, PyErr_Clear, (void))                                                       \
    F(void, PyErr_SetString, (PyObject*, const char*))                                 \
    F(PyObject*, PyErr_GetRaisedException, (void))                                     \
    F(int, PyErr_SetInterruptEx, (int))                                                \
    F(PyThreadState*, PyEval_SaveThread, (void))                                       \
    F(void, PyEval_RestoreThread, (PyThreadState*))                                    \
    F(void, Py_IncRef, (PyObject*))                                                    \
    F(void, Py_DecRef, (PyObject*))
