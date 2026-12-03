#include "json.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#define GGML_ASSERT(x) do { if (!(x)) { std::fprintf(stderr, "nucleo: falla %s\n", #x); std::abort(); } } while (0)

#define JSON_ASSERT GGML_ASSERT
#include <nlohmann/json.hpp>

#include <iterator>
#include <new>
#include <set>
#include <unordered_map>
#include <vector>

using nlohmann::ordered_json;

// a cece_comun_json is the backing value, so any value of a tree can be used as a cece_comun_json
static_assert(sizeof(ordered_json)  <= sizeof(cece_comun_json),  "cece_comun_json storage is too small");
static_assert(alignof(ordered_json) <= alignof(cece_comun_json), "cece_comun_json alignment is too weak");

// runs fn and gives every error of the backing library as a cece_comun_json_error
template <typename F>
static decltype(auto) guard(F && fn) {
    try {
        return fn();
    } catch (const ordered_json::exception & e) {
        throw cece_comun_json_error(e.what());
    }
}

static ordered_json & as_json(cece_comun_json * self) {
    return *reinterpret_cast<ordered_json *>(self);
}

static const ordered_json & as_json(const cece_comun_json * self) {
    return *reinterpret_cast<const ordered_json *>(self);
}

static cece_comun_json & as_common(ordered_json & json) {
    return *reinterpret_cast<cece_comun_json *>(&json);
}

static const cece_comun_json & as_common(const ordered_json & json) {
    return *reinterpret_cast<const cece_comun_json *>(&json);
}

static ordered_json to_json(const cece_comun_json_value & val) {
    switch (val.type) {
        case cece_comun_json_value::VAL_NULL:   return nullptr;
        case cece_comun_json_value::VAL_BOOL:   return val.val_bool;
        case cece_comun_json_value::VAL_INT:    return val.val_int;
        case cece_comun_json_value::VAL_UINT:   return val.val_uint;
        case cece_comun_json_value::VAL_DOUBLE: return val.val_double;
        case cece_comun_json_value::VAL_STRING: return val.val_string;
        case cece_comun_json_value::VAL_JSON:
            // one owner means no one else can see this tree, so it is safe to move it out
            // note: this makes a value single use, same as the json_ref of the backing library
            if (val.val_json.use_count() == 1) {
                return std::move(as_json(val.val_json.get()));
            }
            return as_json(val.val_json.get());
    }

    return nullptr;
}

cece_comun_json_value::cece_comun_json_value(const char * val) {
    if (val) {
        type       = VAL_STRING;
        val_string = val;
    } else {
        type = VAL_NULL;
    }
}

cece_comun_json_value::cece_comun_json_value(const cece_comun_json & val) :
    type(VAL_JSON), val_json(std::make_shared<cece_comun_json>(val)) {}

cece_comun_json_value::cece_comun_json_value(cece_comun_json && val) :
    type(VAL_JSON), val_json(std::make_shared<cece_comun_json>(std::move(val))) {}

// the ctors and get<T>() below are explicit specializations, giving strong symbols
// an explicit instantiation is a weak symbol, dropped by some LTO builds (clang-cl)
template <typename T>
static std::shared_ptr<cece_comun_json> set_json(const std::set<T> & vals) {
    cece_comun_json out = cece_comun_json::array();

    for (const auto & val : vals) {
        out.push_back(val);
    }

    return std::make_shared<cece_comun_json>(std::move(out));
}

// a set value is usable only for the types below
#define COMMON_JSON_SET(...) template <> cece_comun_json_value::cece_comun_json_value(const std::set<__VA_ARGS__> & vals) : type(VAL_JSON), val_json(set_json(vals)) {}

COMMON_JSON_SET(int)
COMMON_JSON_SET(std::string)

#undef COMMON_JSON_SET

template <typename T>
static std::shared_ptr<cece_comun_json> map_json(const T & vals) {
    cece_comun_json out = cece_comun_json::object();

    for (const auto & val : vals) {
        out.set({ val.first, val.second });
    }

    return std::make_shared<cece_comun_json>(std::move(out));
}

// a map value is usable only for the types below
#define COMMON_JSON_MAP(...) template <> cece_comun_json_value::cece_comun_json_value(const std::map<std::string, __VA_ARGS__> & vals) : type(VAL_JSON), val_json(map_json(vals)) {}

COMMON_JSON_MAP(bool)
COMMON_JSON_MAP(std::string)

#undef COMMON_JSON_MAP

// an unordered map value is usable only for the types below
#define COMMON_JSON_UMAP(...) template <> cece_comun_json_value::cece_comun_json_value(const std::unordered_map<std::string, __VA_ARGS__> & vals) : type(VAL_JSON), val_json(map_json(vals)) {}

COMMON_JSON_UMAP(size_t)

#undef COMMON_JSON_UMAP

template <typename T>
static std::shared_ptr<cece_comun_json> vec_json(const std::vector<T> & vals) {
    cece_comun_json out = cece_comun_json::array();

    for (const auto & val : vals) {
        out.push_back(val);
    }

    return std::make_shared<cece_comun_json>(std::move(out));
}

// a vector value is usable only for the types below
// note: std::vector<bool> is not here, its proxy reference does not convert
#define COMMON_JSON_VEC(...) template <> cece_comun_json_value::cece_comun_json_value(const std::vector<__VA_ARGS__> & vals) : type(VAL_JSON), val_json(vec_json(vals)) {}

COMMON_JSON_VEC(int)
COMMON_JSON_VEC(unsigned char)
COMMON_JSON_VEC(unsigned int)
COMMON_JSON_VEC(long)
COMMON_JSON_VEC(unsigned long)
COMMON_JSON_VEC(long long)
COMMON_JSON_VEC(unsigned long long)
COMMON_JSON_VEC(float)
COMMON_JSON_VEC(double)
COMMON_JSON_VEC(std::string)
COMMON_JSON_VEC(std::vector<float>)
COMMON_JSON_VEC(cece_comun_json)

#undef COMMON_JSON_VEC

cece_comun_json_value::cece_comun_json_value(std::initializer_list<cece_comun_json_item> items) :
    type(VAL_JSON), val_json(std::make_shared<cece_comun_json>(items)) {}

// null, same as the backing library
// operator[] turns it into an object, push_back() into an array
cece_comun_json::cece_comun_json() {
    new (storage) ordered_json();
}

cece_comun_json::cece_comun_json(const cece_comun_json & other) {
    new (storage) ordered_json(as_json(&other));
}

cece_comun_json::cece_comun_json(cece_comun_json && other) noexcept {
    new (storage) ordered_json(std::move(as_json(&other)));
}

cece_comun_json::cece_comun_json(std::initializer_list<cece_comun_json_item> items) {
    new (storage) ordered_json(ordered_json::object());

    for (const auto & item : items) {
        set(item);
    }
}

cece_comun_json::cece_comun_json(const cece_comun_json_value & val) {
    new (storage) ordered_json(to_json(val));
}

cece_comun_json::cece_comun_json(std::nullptr_t) {
    new (storage) ordered_json(nullptr);
}

cece_comun_json & cece_comun_json::operator=(cece_comun_json other) noexcept {
    as_json(this).swap(as_json(&other));

    return *this;
}

cece_comun_json::~cece_comun_json() {
    as_json(this).~basic_json();
}

cece_comun_json cece_comun_json::parse(const std::string & text) {
    try {
        // the assignment moves the parsed tree in, it does not copy
        cece_comun_json out;
        as_json(&out) = ordered_json::parse(text);
        return out;
    } catch (const std::exception & e) {
        throw cece_comun_json_error(e.what());
    }
}

cece_comun_json cece_comun_json::parse_no_throw(const std::string & text) {
    cece_comun_json out;
    as_json(&out) = ordered_json::parse(text, nullptr, false);
    return out;
}

bool cece_comun_json::is_discarded() const {
    return as_json(this).is_discarded();
}

cece_comun_json cece_comun_json::array() {
    cece_comun_json out;
    as_json(&out) = ordered_json::array();
    return out;
}

cece_comun_json cece_comun_json::array(std::initializer_list<cece_comun_json_value> vals) {
    cece_comun_json out;
    ordered_json & arr = as_json(&out);
    arr = ordered_json::array();

    for (const auto & val : vals) {
        arr.push_back(to_json(val));
    }

    return out;
}

cece_comun_json cece_comun_json::object() {
    cece_comun_json out;
    as_json(&out) = ordered_json::object();
    return out;
}

cece_comun_json cece_comun_json::object(std::initializer_list<cece_comun_json_item> items) {
    return cece_comun_json(items);
}

cece_comun_json cece_comun_json::make(const cece_comun_json_value & val) {
    return cece_comun_json(val);
}

bool cece_comun_json::is_null()           const { return as_json(this).is_null(); }
bool cece_comun_json::is_object()         const { return as_json(this).is_object(); }
bool cece_comun_json::is_array()          const { return as_json(this).is_array(); }
bool cece_comun_json::is_string()         const { return as_json(this).is_string(); }
bool cece_comun_json::is_boolean()        const { return as_json(this).is_boolean(); }
bool cece_comun_json::is_number()         const { return as_json(this).is_number(); }
bool cece_comun_json::is_number_integer() const { return as_json(this).is_number_integer(); }
bool cece_comun_json::is_number_float()   const { return as_json(this).is_number_float(); }

bool   cece_comun_json::empty() const { return as_json(this).empty(); }
size_t cece_comun_json::size()  const { return as_json(this).size(); }

bool cece_comun_json::contains(const std::string & key) const {
    return as_json(this).contains(key);
}

bool cece_comun_json::operator==(const cece_comun_json_value & val) const {
    // compare a tree in place, to_json() would copy it
    if (val.type == cece_comun_json_value::VAL_JSON) {
        return as_json(this) == as_json(val.val_json.get());
    }
    return as_json(this) == to_json(val);
}

bool cece_comun_json::operator!=(const cece_comun_json_value & val) const {
    return !(*this == val);
}

cece_comun_json       & cece_comun_json::at(const std::string & key)       { return guard([&]() -> cece_comun_json       & { return as_common(as_json(this).at(key)); }); }
const cece_comun_json & cece_comun_json::at(const std::string & key) const { return guard([&]() -> const cece_comun_json & { return as_common(as_json(this).at(key)); }); }
cece_comun_json       & cece_comun_json::at(size_t idx)                    { return guard([&]() -> cece_comun_json       & { return as_common(as_json(this).at(idx)); }); }
const cece_comun_json & cece_comun_json::at(size_t idx)              const { return guard([&]() -> const cece_comun_json & { return as_common(as_json(this).at(idx)); }); }

cece_comun_json       & cece_comun_json::operator[](const std::string & key)       { return guard([&]() -> cece_comun_json       & { return as_common(as_json(this)[key]); }); }
const cece_comun_json & cece_comun_json::operator[](const std::string & key) const { return guard([&]() -> const cece_comun_json & { return as_common(as_json(this).at(key)); }); }
cece_comun_json       & cece_comun_json::operator[](size_t idx)                    { return guard([&]() -> cece_comun_json       & { return as_common(as_json(this)[idx]); }); }
const cece_comun_json & cece_comun_json::operator[](size_t idx)              const { return guard([&]() -> const cece_comun_json & { return as_common(as_json(this).at(idx)); }); }

cece_comun_json       & cece_comun_json::front()       { return as_common(as_json(this).front()); }
const cece_comun_json & cece_comun_json::front() const { return as_common(as_json(this).front()); }
cece_comun_json       & cece_comun_json::back()        { return as_common(as_json(this).back()); }
const cece_comun_json & cece_comun_json::back()  const { return as_common(as_json(this).back()); }

void cece_comun_json::clear() {
    as_json(this).clear();
}

void cece_comun_json::erase(const std::string & key) {
    guard([&] { as_json(this).erase(key); });
}

void cece_comun_json::erase(size_t idx) {
    guard([&] { as_json(this).erase(idx); });
}

void cece_comun_json::assign(const cece_comun_json_value & val) {
    as_json(this) = to_json(val);
}

void cece_comun_json::set(const cece_comun_json_item & item) {
    guard([&] { as_json(this)[item.key] = to_json(item.val); });
}

void cece_comun_json::push_back(const cece_comun_json_value & val) {
    guard([&] { as_json(this).push_back(to_json(val)); });
}

void cece_comun_json::push_back(std::initializer_list<cece_comun_json_item> items) {
    cece_comun_json val(items);

    guard([&] { as_json(this).push_back(std::move(as_json(&val))); });
}

size_t cece_comun_json::count(const std::string & key) const {
    return as_json(this).count(key);
}

void cece_comun_json::insert(const cece_comun_json & vals) {
    guard([&] {
        ordered_json & self = as_json(this);

        self.insert(self.end(), as_json(&vals).begin(), as_json(&vals).end());
    });
}

std::string cece_comun_json::dump(int indent) const {
    return guard([&] { return as_json(this).dump(indent); });
}

std::string cece_comun_json::dump_safe(int indent) const {
    return as_json(this).dump(indent, ' ', false, ordered_json::error_handler_t::replace);
}

// an array is indexed directly, an object needs a walk from the start
cece_comun_json & cece_comun_json::iterator::operator*() const {
    return guard([&]() -> cece_comun_json & {
        ordered_json & j = as_json(node);

        if (j.is_object()) {
            return as_common(std::next(j.begin(), idx).value());
        }
        if (j.is_array()) {
            return as_common(j[idx]);
        }

        // a plain value gives itself once, same as the backing library
        return *node;
    });
}

std::string cece_comun_json::iterator::key() const {
    return guard([&] { return std::next(as_json(node).begin(), idx).key(); });
}

cece_comun_json::iterator cece_comun_json::begin() const {
    return iterator(const_cast<cece_comun_json *>(this), 0);
}

cece_comun_json::iterator cece_comun_json::end() const {
    return iterator(const_cast<cece_comun_json *>(this), size());
}

// the keys follow the backing library: the index for an array, "" for a plain value
cece_comun_json::items_view::entry cece_comun_json::items_view::iterator::operator*() const {
    return guard([&]() -> entry {
        ordered_json & j = as_json(node);

        if (j.is_object()) {
            auto it = std::next(j.begin(), idx);

            return { it.key(), as_common(it.value()) };
        }
        if (j.is_array()) {
            return { std::to_string(idx), as_common(j[idx]) };
        }

        return { std::string(), *node };
    });
}

cece_comun_json::items_view cece_comun_json::items() const {
    return items_view(const_cast<cece_comun_json *>(this), size());
}

// the backing library cannot build a cece_comun_json, so this one is just a copy
template <> cece_comun_json cece_comun_json::get<cece_comun_json>() const {
    return *this;
}

// get<T>() is usable only for the types below

#define COMMON_JSON_GET(...) template <> __VA_ARGS__ cece_comun_json::get<__VA_ARGS__>() const { return guard([&] { return as_json(this).get<__VA_ARGS__>(); }); }

COMMON_JSON_GET(bool)
COMMON_JSON_GET(int)
COMMON_JSON_GET(unsigned int)
COMMON_JSON_GET(long)
COMMON_JSON_GET(unsigned long)
COMMON_JSON_GET(long long)
COMMON_JSON_GET(unsigned long long)
COMMON_JSON_GET(float)
COMMON_JSON_GET(double)
COMMON_JSON_GET(std::string)
COMMON_JSON_GET(std::vector<float>)
COMMON_JSON_GET(std::vector<std::string>)
COMMON_JSON_GET(std::set<std::string>)
COMMON_JSON_GET(std::vector<int>)
COMMON_JSON_GET(std::vector<size_t>)
COMMON_JSON_GET(std::unordered_map<std::string, size_t>)

#undef COMMON_JSON_GET

// must stay below the get<std::string> specialization
cece_comun_json::operator std::string() const {
    return get<std::string>();
}

std::string cece_comun_json::value(const std::string & key, const char * def) const {
    return contains(key) ? at(key).get<std::string>() : std::string(def);
}
