#include "config.h"

#include "torrent/object_stream.h"

#include <algorithm>
#include <charconv>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>

#include "torrent/object.h"
#include "torrent/object_static_map.h"
#include "torrent/utils/functional.h"
#include "utils/sha1.h"
#include "utils/sha256.h"

namespace torrent {

static bool
object_read_string(std::istream* input, std::string& str) {
  uint32_t remaining;
  *input >> remaining;

  if (input->fail() || input->get() != ':')
    return false;

  // Limit to 32 MiB, used in many clients.
  if (remaining > 1 << 25)
    return false;

  str.clear();

  while (remaining != 0) {
    // Read in chunks of 64 KiB, it is very unlikely that a bencode stream is really that large so
    // we're assuming this fails at some point.
    uint32_t read_size = std::min<uint32_t>(remaining, 1 << 16);

    str.resize(str.size() + read_size);

    input->read(str.data() + str.size() - read_size, read_size);

    if (input->gcount() != read_size)
      return false;

    remaining -= read_size;
  }

  return !input->fail();
}

static const char*
object_read_bencode_c_value(const char* first, const char* last, int64_t& value) {
  auto errc = std::from_chars(first, last, value, 10);

  if (errc.ec != std::errc() || errc.ptr == first)
    throw torrent::bencode_error("Invalid bencode data: invalid integer.");

  if (errc.ptr >= last || *errc.ptr != 'e')
    throw torrent::bencode_error("Invalid bencode data: missing 'e' terminator.");

  if (*first == '-') {
    if (value == 0)
      throw torrent::bencode_error("Invalid bencode data: negative zero is not allowed.");

    if (*(first + 1) == '0' && errc.ptr != first + 2)
      throw torrent::bencode_error("Invalid bencode data: leading zeros are not allowed.");

  } else {
    if (*first == '0' && errc.ptr != first + 1)
      throw torrent::bencode_error("Invalid bencode data: leading zeros are not allowed.");
  }

  return errc.ptr + 1;
}

raw_string
object_read_bencode_c_string(const char* first, const char* last) {
  uint32_t length{};

  auto errc = std::from_chars(first, last, length, 10);

  if (errc.ec != std::errc() || errc.ptr == first || errc.ptr == last || *errc.ptr != ':')
    throw torrent::bencode_error("Invalid bencode data: string length is invalid.");

  if (std::distance(errc.ptr + 1, last) < static_cast<std::ptrdiff_t>(length))
    throw torrent::bencode_error("Invalid bencode data: string length exceeds available data.");

  return raw_string(errc.ptr + 1, length);
}

// Could consider making this non-recursive, but they seldomly are
// deep enough to make that worth-while.
void
object_read_bencode(std::istream* input, Object* object, uint32_t depth) {
  int c;

  switch ((c = input->peek())) {
  case 'i':
    input->get();

    *object = Object::create_value();
    *input >> object->as_value();

    if (input->get() != 'e')
      break;

    return;

  case 'l':
    input->get();
    *object = Object::create_list();

    if (++depth >= 1024)
      break;

    while (input->good()) {
      if (input->peek() == 'e') {
	input->get();
	return;
      }

      auto& obj = object->as_list().emplace_back();
      object_read_bencode(input, &obj, depth);

      // The unordered flag is inherited also from list elements who
      // have been marked as unordered, though e.g. unordered strings
      // in the list itself does not cause this flag to be set.
      if (obj.flags() & Object::flag_unordered)
        object->set_internal_flags(Object::flag_unordered);
    }

    break;

  case 'd': {
    input->get();
    *object = Object::create_map();

    if (++depth >= 1024)
      break;

    Object::string_type last;

    while (input->good()) {
      if (input->peek() == 'e') {
	input->get();
	return;
      }

      Object::string_type str;

      if (!object_read_string(input, str))
	break;

      // We do not set flag_unordered if the first key was zero
      // length, while multiple zero length keys will trigger the
      // unordered_flag.
      if (str <= last && !object->as_map().empty())
        object->set_internal_flags(Object::flag_unordered);

      Object* value = &object->as_map()[str];
      object_read_bencode(input, value, depth);

      if (value->flags() & Object::flag_unordered)
        object->set_internal_flags(Object::flag_unordered);

      str.swap(last);
    }

    break;
  }

  default:
    if (c >= '0' && c <= '9') {
      *object = Object::create_string();

      if (object_read_string(input, object->as_string()))
        return;
    }

    break;
  }

  input->setstate(std::istream::failbit);
  object->clear();
}

const char*
object_read_bencode_c(const char* first, const char* last, Object* object, uint32_t depth) {
  if (first == last)
    throw torrent::bencode_error("Invalid bencode data.");

  switch (*first) {
  case 'i':
    *object = Object::create_value();
    return object_read_bencode_c_value(first + 1, last, object->as_value());

  case 'l':
    if (++depth >= 1024)
      break;

    first++;
    *object = Object::create_list();

    while (first != last) {
      if (*first == 'e')
	return first + 1;

      auto& obj = object->as_list().emplace_back();
      first = object_read_bencode_c(first, last, &obj, depth);

      // The unordered flag is inherited also from list elements who
      // have been marked as unordered, though e.g. unordered strings
      // in the list itself does not cause this flag to be set.
      if (obj.flags() & Object::flag_unordered)
        object->set_internal_flags(Object::flag_unordered);
    }

    break;

  case 'd': {
    if (++depth >= 1024)
      break;

    first++;
    *object = Object::create_map();

    Object::string_type prev;

    while (first != last) {
      if (*first == 'e')
	return first + 1;

      raw_string raw_str = object_read_bencode_c_string(first, last);
      first = raw_str.end();

      Object::string_type str = raw_str.as_string();

      // We do not set flag_unordered if the first key was zero
      // length, while multiple zero length keys will trigger the
      // unordered_flag.
      if (str <= prev && !object->as_map().empty())
        object->set_internal_flags(Object::flag_unordered);

      Object* value = &object->as_map()[str];
      first = object_read_bencode_c(first, last, value, depth);

      if (value->flags() & Object::flag_unordered)
        object->set_internal_flags(Object::flag_unordered);

      str.swap(prev);
    }

    break;
  }

  default:
    if (*first < '0' || *first > '9')
      throw torrent::bencode_error("Invalid bencode data.");

    raw_string raw_str = object_read_bencode_c_string(first, last);
    *object = raw_str.as_string();

    return raw_str.end();
  }

  object->clear();
  throw torrent::bencode_error("Invalid bencode data.");
}

static bool object_is_not_digit(char c) { return c < '0' || c > '9'; }

const char*
object_read_bencode_skip_c(const char* first, const char* last) {
  char stack[128] = { 0 };
  char* stack_itr = stack;

  while (first != last) {
    if (*first == 'e') {
      if (stack_itr-- == stack)
        throw torrent::bencode_error("Invalid bencode data.");

      first++;

      if (stack_itr == stack)
        return first;

      continue;
    }

    // Currently reading a dictionary, so ensure the first entry is a
    // string.
    if (*stack_itr && (first = object_read_bencode_c_string(first, last).end()) == last)
      break;

    switch (*first) {
    case 'i':
      if (++first == last)
        throw torrent::bencode_error("Invalid bencode data.");

      if (*first == '-') {
        if (++first == last || *first == '0')
          throw torrent::bencode_error("Invalid bencode data.");
      }

      first = std::find_if(first, last, &object_is_not_digit);

      if (first == last || *first++ != 'e')
        throw torrent::bencode_error("Invalid bencode data.");

      break;

    case 'l':
    case 'd':
      if (++stack_itr == stack + 128)
        throw torrent::bencode_error("Invalid bencode data.");

      *stack_itr = (*first++ == 'd');
      continue;

    default:
      first = object_read_bencode_c_string(first, last).end();
    }

    if (stack_itr == stack)
      return first;
  }

  throw torrent::bencode_error("Invalid bencode data.");
}

static const char*
object_read_bencode_raw_c(const char* first, const char* last, torrent::Object* object, char type) {
  const char* tmp = first;
  first = object_read_bencode_skip_c(first, last);

  raw_bencode obj = raw_bencode(tmp, std::distance(tmp, first));

//   if (obj.is_empty())
//     throw torrent::bencode_error("Invalid bencode data.");

  switch (type) {
  case 'S':
    if (obj.is_raw_string())
      *object = obj.as_raw_string();
    break;
  case 'L':
    if (obj.is_raw_list())
      *object = obj.as_raw_list();
    break;
  case 'M':
    if (obj.is_raw_map())
      *object = obj.as_raw_map();
    break;
  default:
    *object = obj;
  }

  return first;
}

// Would be nice to have a straight stream to hash conversion.
std::string
object_sha1(const Object* object) {
  Sha1 sha;
  char buffer[1024];

  sha.init();
  object_write_bencode_c(&object_write_to_sha1, &sha, object_buffer_t(buffer, buffer + 1024), object);
  sha.final_c(buffer);

  return std::string(buffer, 20);
}

std::string
object_sha256(const Object* object) {
  Sha256 sha;
  char buffer[1024];

  sha.init();
  object_write_bencode_c(&object_write_to_sha256, &sha, object_buffer_t(buffer, buffer + 1024), object);

  auto digest = sha.final();
  return std::string(digest.data(), digest.size());
}

std::istream&
operator >> (std::istream& input, Object& object) {
  std::locale locale = input.imbue(std::locale::classic());

  object.clear();
  object_read_bencode(&input, &object);

  input.imbue(locale);
  return input;
}

std::ostream&
operator << (std::ostream& output, const Object& object) {
  object_write_bencode(&output, &object);
  return output;
}

struct object_write_data_t {
  object_write_t writeFunc;
  void* data;

  object_buffer_t buffer;
  char* pos;
};

static void
object_write_bencode_c_string(object_write_data_t* output, const char* srcData, uint32_t srcLength) {
  while (srcLength != 0) {
    uint32_t len = std::min<uint32_t>(srcLength, std::distance(output->pos, output->buffer.second));
    std::memcpy(output->pos, srcData, len);

    output->pos += len;

    if (output->pos == output->buffer.second) {
      output->buffer = output->writeFunc(output->data, output->buffer);
      output->pos = output->buffer.first;

      if (output->buffer.first == output->buffer.second)
        return;
    }

    srcData += len;
    srcLength -= len;
  }
}

static void
object_write_bencode_c_char(object_write_data_t* output, char src) {
  if (output->pos == output->buffer.second) {
    output->buffer = output->writeFunc(output->data, output->buffer);
    output->pos = output->buffer.first;

    if (output->buffer.first == output->buffer.second)
      return;
  }

  *output->pos++ = src;
}

// A new wheel. Look, how shiny and new.
static void
object_write_bencode_c_value(object_write_data_t* output, int64_t src) {
  if (src == 0)
    return object_write_bencode_c_char(output, '0');

  uint64_t value;

  if (src < 0) {
    object_write_bencode_c_char(output, '-');
    value = -static_cast<uint64_t>(src);
  } else {
    value = static_cast<uint64_t>(src);
  }

  char buffer[20];
  char* first = buffer + 20;

  // We don't need locale support, so just do this directly.
  while (value != 0) {
    *--first = '0' + value % 10;

    value /= 10;
  }

  object_write_bencode_c_string(output, first, 20 - std::distance(buffer, first));
}

static void
object_write_bencode_c_obj_value(object_write_data_t* output, int64_t value) {
  object_write_bencode_c_char(output, 'i');
  object_write_bencode_c_value(output, value);
  object_write_bencode_c_char(output, 'e');
}

static void
object_write_bencode_c_obj_string(object_write_data_t* output, const char* data, uint32_t size) {
  object_write_bencode_c_value(output, size);
  object_write_bencode_c_char(output, ':');
  object_write_bencode_c_string(output, data, size);
}

static void
object_write_bencode_c_obj_string(object_write_data_t* output, const std::string& str) {
  object_write_bencode_c_obj_string(output, str.c_str(), str.size());
}

static void
object_write_bencode_c_object(object_write_data_t* output, const Object* object, uint32_t skip_mask) {
  switch (object->type()) {
  case Object::TYPE_NONE: break;
  case Object::TYPE_RAW_BENCODE:
  {
    raw_bencode raw = object->as_raw_bencode();
    object_write_bencode_c_string(output, raw.begin(), raw.size());
    break;
  }
  case Object::TYPE_RAW_STRING: 
  {
    raw_string raw = object->as_raw_string();
    object_write_bencode_c_value(output, raw.size());
    object_write_bencode_c_char(output, ':');
    object_write_bencode_c_string(output, raw.begin(), raw.size());
    break;
  }
  case Object::TYPE_RAW_LIST: 
  {
    raw_list raw = object->as_raw_list();
    object_write_bencode_c_char(output, 'l');
    object_write_bencode_c_string(output, raw.begin(), raw.size());
    object_write_bencode_c_char(output, 'e');
    break;
  }
  case Object::TYPE_RAW_MAP:
  {
    raw_map raw = object->as_raw_map();
    object_write_bencode_c_char(output, 'd');
    object_write_bencode_c_string(output, raw.begin(), raw.size());
    object_write_bencode_c_char(output, 'e');
    break;
  }
  case Object::TYPE_VALUE: object_write_bencode_c_obj_value(output, object->as_value()); break;
  case Object::TYPE_STRING: object_write_bencode_c_obj_string(output, object->as_string()); break;

  case Object::TYPE_LIST:
    object_write_bencode_c_char(output, 'l');

    for (const auto& list : object->as_list()) {
      if (list.is_empty() || list.flags() & skip_mask)
        continue;

      object_write_bencode_c_object(output, &list, skip_mask);
    }

    object_write_bencode_c_char(output, 'e');
    break;

  case Object::TYPE_MAP:
    object_write_bencode_c_char(output, 'd');

    for (const auto& map : object->as_map()) {
      if (map.second.is_empty() || map.second.flags() & skip_mask)
        continue;

      object_write_bencode_c_obj_string(output, map.first);
      object_write_bencode_c_object(output, &map.second, skip_mask);
    }

    object_write_bencode_c_char(output, 'e');
    break;
  case Object::TYPE_DICT_KEY:
    throw torrent::bencode_error("Cannot bencode internal dict_key type.");
  }
}

void
object_write_bencode(std::ostream* output, const Object* object, uint32_t skip_mask) {
  char buffer[1024];
  object_write_bencode_c(&object_write_to_stream, output, object_buffer_t(buffer, buffer + 1024), object, skip_mask);
}

object_buffer_t
object_write_bencode(char* first, char* last, const Object* object, uint32_t skip_mask) {
  object_buffer_t buffer = object_buffer_t(first, last);
  return object_write_bencode_c(&object_write_to_buffer, &buffer, buffer, object, skip_mask);
}

object_buffer_t
object_write_bencode_c(object_write_t writeFunc,
                       void* data,
                       object_buffer_t buffer,
                       const Object* object,
                       uint32_t skip_mask) {
  object_write_data_t output;
  output.writeFunc = writeFunc;
  output.data      = data;
  output.buffer    = buffer;
  output.pos       = buffer.first;

  if (!(object->flags() & skip_mask))
    object_write_bencode_c_object(&output, object, skip_mask);

  // Don't flush the buffer.
  if (output.pos == output.buffer.first)
    return output.buffer;

  return output.writeFunc(output.data, object_buffer_t(output.buffer.first, output.pos));
}

object_buffer_t
object_write_to_buffer([[maybe_unused]] void* data, object_buffer_t buffer) {
  if (buffer.first == buffer.second)
    throw internal_error("object_write_to_buffer(...) buffer overflow.");

  // Hmm... this does something weird...
  return object_buffer_t(buffer.second, buffer.second);
}

object_buffer_t
object_write_to_sha1(void* data, object_buffer_t buffer) {
  static_cast<Sha1*>(data)->update(buffer.first, std::distance(buffer.first, buffer.second));

  return buffer;
}

object_buffer_t
object_write_to_sha256(void* data, object_buffer_t buffer) {
  static_cast<Sha256*>(data)->update(buffer.first, std::distance(buffer.first, buffer.second));

  return buffer;
}

object_buffer_t
object_write_to_stream(void* data, object_buffer_t buffer) {
  static_cast<std::ostream*>(data)->write(buffer.first, std::distance(buffer.first, buffer.second));

  if (static_cast<std::ostream*>(data)->bad())
    return object_buffer_t(buffer.first, buffer.first);

  return buffer;
}

object_buffer_t
object_write_to_size(void* data, object_buffer_t buffer) {
  *static_cast<uint64_t*>(data) += std::distance(buffer.first, buffer.second);

  return buffer;
}

//
// static_map operations:
//

const char*
static_map_read_bencode_c(const char* first,
                         const char* last,
                         static_map_entry_type* entry_values,
                         const static_map_mapping_type* first_key,
                         const static_map_mapping_type* last_key) {
  // Temp hack... validate that we got valid bencode data...
//   {
//     torrent::Object obj;
//     if (object_read_bencode_c(first, last, &obj) != last) {
//       std::string escaped = copy_escape_html(first, last);

//       char buffer[1024];
//       sprintf(buffer, "Verified wrong, %u, '%u', '%s'.", std::distance(first, last), (unsigned int)*first, escaped.c_str());

//       throw torrent::internal_error("Invalid bencode data.");
//     }
//   }

  if (first == last || *first++ != 'd')
    throw torrent::bencode_error("Invalid bencode data.");

  static_map_stack_type stack[8];
  static_map_stack_type* stack_itr = stack;
  stack_itr->clear();

  char current_key[static_map_mapping_type::max_key_size + 2] = "";

  while (first != last) {
    // End a dictionary/list or the whole stream.
    if (*first == 'e') {
      first++;

      if (stack_itr == stack)
        return first;

      stack_itr--;
      continue;
    }

    raw_string raw_key = object_read_bencode_c_string(first, last);
    first = raw_key.end();

    // Optimze this buy directly copying into 'current_key'.
    //
    // The max length of 'current_key' is one char more than the
    // mapping key so any bencode which exceeds that will always fail
    // to find a match.
    if (raw_key.size() >= static_map_mapping_type::max_key_size - stack_itr->next_key) {
      first = object_read_bencode_skip_c(first, last);
      continue;
    }

    memcpy(current_key + stack_itr->next_key, raw_key.data(), raw_key.size());
    current_key[stack_itr->next_key + raw_key.size()] = '\0';

    // Locate the right key. Optimize this by remembering previous
    // position...
    static_map_key_search_result key_search = find_key_match(first_key, last_key, current_key);

    // We're not interest in this object, skip it.
    if (key_search.second == 0) {
      first = object_read_bencode_skip_c(first, last);
      continue;
    }

    // Check if we're interested in any dictionaries/lists entries
    // under this key.
    //
    // Note that 'find_key_match' only returns 'key_search.second !=
    // 0' for keys where the next characters are '\0', '::' or '[]'.
    switch (key_search.first->key[key_search.second]) {
    case '\0':
      first = object_read_bencode_c(first, last, &entry_values[key_search.first->index].object);
      first_key = key_search.first + 1;
      break;

    case '*':
      first = object_read_bencode_raw_c(first, last,
                                        &entry_values[key_search.first->index].object,
                                        key_search.first->key[key_search.second + 1]);
      first_key = key_search.first + 1;
      break;
    case ':':
      if (first == last)
        break;

      // The bencode object isn't a list. This should either skip it
      // or produce an error.
      if (*first++ != 'd') {
        first = object_read_bencode_skip_c(first - 1, last);
        break;
      }

      if (++stack_itr == stack + 8)
        throw torrent::bencode_error("Invalid bencode data.");

      stack_itr->set_key_index((stack_itr - 1)->next_key, key_search.second, 2);

      current_key[key_search.second] = ':';
      current_key[key_search.second + 1] = ':';
      break;

    case '[':
    {
      if (first == last)
        break;

      // The bencode object isn't a list. This should either skip it
      // or produce an error.
      if (*first++ != 'l') {
        first = object_read_bencode_skip_c(first - 1, last);
        break;
      }

      first_key = key_search.first;

      while (first != last) {
        if (*first == 'e') {
          first++;
          break;
        }

        if (first_key->key[key_search.second + 2] == '*') {
          first = object_read_bencode_raw_c(first, last,
                                            &entry_values[first_key->index].object,
                                            key_search.first->key[key_search.second + 1]);
        } else {
          first = object_read_bencode_c(first, last, &entry_values[first_key->index].object);
        }

        if (++first_key == last_key || strcmp(first_key->key, (first_key - 1)->key) != 0) {
          while (first != last) {
            if (*first == 'e') {
              first++;
              break;
            }

            first = object_read_bencode_skip_c(first, last);
          }

          break;
        }
      }

      break;
    }
    default:
      throw internal_error("static_map_read_bencode_c: key_search.first->key[base] returned invalid character.");
    }
  }

  throw torrent::bencode_error("Invalid bencode data.");
}

static void
static_map_write_bencode_c_values(object_write_data_t* output,
                                 const static_map_entry_type* entry_values,
                                 const static_map_mapping_type* first_key,
                                 const static_map_mapping_type* last_key) {
  const char* prev_key = NULL;

  static_map_stack_type stack[8];
  static_map_stack_type* stack_itr = stack;
  stack_itr->clear();

  object_write_bencode_c_char(output, 'd');

  while (first_key != last_key) {
    if (entry_values[first_key->index].object.is_empty()) {
      first_key++;
      continue;
    }

    // Compare the keys to see if they are part of the same
    // dictionaries/lists.
    unsigned int base_size = utils::count_base(first_key->key, first_key->key + stack_itr->next_key,
                                               prev_key, prev_key + stack_itr->next_key);

    while (base_size < stack_itr->next_key) {
      object_write_bencode_c_char(output, 'e');
      stack_itr--;
    }

    const char* key_begin = first_key->key + stack_itr->next_key;

    do {
      const char* key_end = first_key->find_key_end(key_begin);

      if (stack_itr->obj_type == Object::TYPE_MAP)
        object_write_bencode_c_obj_string(output, key_begin, std::distance(key_begin, key_end));

      // Check if '::' or '[' were found...
      if (*key_end == ':' && *(key_end + 1) == ':') {
        (++stack_itr)->set_key_index(std::distance(first_key->key, key_begin),
                                     std::distance(first_key->key, key_end), 2);

        key_begin = key_end + 2;
        object_write_bencode_c_char(output, 'd');
        continue;
      }

      // Handle "foo[]..." entries. We iterate once for each "foo[]"
      // found in the key list.
      if (*key_end == '[' && *(key_end + 1) == ']') {
        (++stack_itr)->set_key_index(std::distance(first_key->key, key_begin),
                                     std::distance(first_key->key, key_end), 2,
                                     Object::TYPE_LIST);

        key_begin = key_end + 2;
        object_write_bencode_c_char(output, 'l');
        continue;
      }

      // We have a leaf object.
      if (*key_end != '\0' && *key_end != '*')
        throw internal_error("static_map_type key is invalid.");

      object_write_bencode_c_object(output, &entry_values[first_key->index].object, 0);

      break;
    } while (true);

    prev_key = (first_key++)->key;
  }

  do {
    object_write_bencode_c_char(output, 'e');
  } while (stack_itr-- != stack);
}

object_buffer_t
static_map_write_bencode_c_wrap(object_write_t writeFunc,
                               void* data,
                               object_buffer_t buffer,
                               const static_map_entry_type* entry_values,
                               const static_map_mapping_type* first_key,
                               const static_map_mapping_type* last_key) {
  object_write_data_t output;
  output.writeFunc = writeFunc;
  output.data      = data;
  output.buffer    = buffer;
  output.pos       = buffer.first;

  static_map_write_bencode_c_values(&output, entry_values, first_key, last_key);

  // DEBUG: Remove this.
//   {
//     torrent::Object obj;
//     if (object_read_bencode_c(output.buffer.first, output.pos, &obj) != output.pos) {
//       std::string escaped = copy_escape_html(output.buffer.first, output.pos);

//       //char buffer[1024];
//       //      sprintf(buffer, "Verified wrong, %u, '%u', '%s'.", std::distanescaped.c_str());

//       throw torrent::internal_error("Invalid bencode data generated: '" + escaped + "'");
//     }
//   }

  // Don't flush the buffer.
  if (output.pos == output.buffer.first)
    return output.buffer;

  return output.writeFunc(output.data, object_buffer_t(output.buffer.first, output.pos));
}

} // namespace torrent
