#include <lucid/lucid.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                                  \
    do                                                                               \
    {                                                                                \
        if (!(cond))                                                                 \
        {                                                                            \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                                \
        }                                                                            \
    } while (0)

static int str_equals(lucid_str text, const char *expected)
{
    size_t length = strlen(expected);
    return text.length == length &&
           (length == 0 || memcmp(text.data, expected, length) == 0);
}

static int read_all(const char *path, unsigned char **out_data, size_t *out_length)
{
    FILE *file = fopen(path, "rb");
    if (!file)
    {
        return 0;
    }
    if (fseek(file, 0, SEEK_END) != 0)
    {
        fclose(file);
        return 0;
    }
    long size = ftell(file);
    if (size < 0 || fseek(file, 0, SEEK_SET) != 0)
    {
        fclose(file);
        return 0;
    }
    unsigned char *data = (unsigned char *)malloc((size_t)size + 1);
    if (!data)
    {
        fclose(file);
        return 0;
    }
    size_t read = fread(data, 1, (size_t)size, file);
    fclose(file);
    if (read != (size_t)size)
    {
        free(data);
        return 0;
    }
    *out_data = data;
    *out_length = read;
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        fprintf(stderr, "usage: c_api_smoke <smoke.lux>\n");
        return 2;
    }
    CHECK(lucid_version_string() != NULL);
    CHECK(strcmp(lucid_version_string(), "1.0.0") == 0);

    unsigned char *bytes = NULL;
    size_t length = 0;
    CHECK(read_all(argv[1], &bytes, &length));
    CHECK(length > 32);

    lucid_error error;
    memset(&error, 0, sizeof(error));
    lucid_runtime *runtime = NULL;
    CHECK(lucid_runtime_create(&runtime, &error) == LUCID_OK);
    CHECK(runtime != NULL);
    CHECK(lucid_runtime_create(NULL, &error) == LUCID_ERR_INVALID_ARGUMENT);
    lucid_error_set_message(&error, LUCID_ERR_HOST, "helper message");
    CHECK(error.status == LUCID_ERR_HOST);
    CHECK(strcmp(error.message, "helper message") == 0);

    lucid_module module;
    module.token = 0;
    CHECK(lucid_module_load(runtime, bytes, length, &module, &error) == LUCID_OK);
    CHECK(module.token != 0);

    /* Malformed input is rejected cleanly. */
    lucid_module bad_module;
    CHECK(lucid_module_load(runtime, "junk", 4, &bad_module, &error) == LUCID_ERR_BAD_MODULE);
    CHECK(bad_module.token == 0);
    CHECK(lucid_module_get_info(runtime, module, NULL, &error) == LUCID_ERR_INVALID_ARGUMENT);

    lucid_module_details details;
    CHECK(lucid_module_get_info(runtime, module, &details, &error) == LUCID_OK);
    CHECK(str_equals(details.name, "smoke"));
    CHECK(details.format_major == 1 && details.format_minor == 0);
    CHECK(details.state_count == 4);
    CHECK(details.export_count == 5);
    CHECK(details.import_count == 0);
    CHECK(details.source_count == 1);
    CHECK(details.source_hash.length == 71);

    uint32_t source_count = 0;
    CHECK(lucid_module_source_count(runtime, module, &source_count, &error) == LUCID_OK);
    CHECK(source_count == 1);
    lucid_str source_name;
    CHECK(lucid_module_source_name(runtime, module, 0, &source_name, &error) == LUCID_OK);

    uint32_t state_count = 0;
    CHECK(lucid_module_state_count(runtime, module, &state_count, &error) == LUCID_OK);
    CHECK(state_count == 4);
    lucid_state_info state_info;
    CHECK(lucid_module_get_state_info(runtime, module, 0, &state_info, &error) == LUCID_OK);
    CHECK(str_equals(state_info.name, "smoke.counter"));
    CHECK((state_info.flags & LUCID_STATE_ABI_COMPATIBLE) != 0);

    uint32_t export_count = 0;
    CHECK(lucid_module_export_count(runtime, module, &export_count, &error) == LUCID_OK);
    CHECK(export_count == 5);
    lucid_export_info add_info;
    lucid_export_info export_info;
    memset(&add_info, 0, sizeof(add_info));
    int found_add = 0;
    uint32_t i;
    for (i = 0; i < export_count; ++i)
    {
        CHECK(lucid_module_get_export_info(runtime, module, i, &export_info, &error) ==
              LUCID_OK);
        if (str_equals(export_info.name, "smoke.add"))
        {
            add_info = export_info;
            found_add = 1;
        }
    }
    CHECK(found_add);
    lucid_type_info fn_info;
    CHECK(lucid_type_get_info(runtime, add_info.type, &fn_info, &error) == LUCID_OK);
    CHECK(fn_info.kind == LUCID_TYPE_FUNCTION);
    CHECK(fn_info.param_count == 2);
    CHECK(fn_info.child_count == 3);
    lucid_type child_type;
    CHECK(lucid_type_get_child(runtime, add_info.type, 1, &child_type, &error) == LUCID_OK);
    lucid_type_info child_info;
    CHECK(lucid_type_get_info(runtime, child_type, &child_info, &error) == LUCID_OK);
    CHECK(child_info.kind == LUCID_TYPE_INT);

    uint32_t import_count = 0;
    CHECK(lucid_module_import_count(runtime, module, &import_count, &error) == LUCID_OK);
    CHECK(import_count == 0);
    CHECK(lucid_module_find_type(runtime, module, lucid_str_from_cstr("smoke.Missing"),
                                 &child_type, &error) == LUCID_ERR_UNKNOWN_TYPE);

    lucid_bytes manifest;
    memset(&manifest, 0, sizeof(manifest));
    CHECK(lucid_module_manifest_json(runtime, module, 0, &manifest, &error) == LUCID_OK);
    CHECK(manifest.data != NULL && manifest.length > 20);
    CHECK(memcmp(manifest.data, "{\"schema\":\"lucid.manifest/1\"", 27) == 0);
    lucid_bytes_release(runtime, &manifest);
    CHECK(manifest.data == NULL && manifest.length == 0);

    lucid_limits limits = lucid_limits_default();
    lucid_instance instance;
    CHECK(lucid_instance_create(runtime, module, &limits, NULL, 0, &instance, &error) ==
          LUCID_OK);

    lucid_value args[2];
    args[0] = lucid_value_int(2);
    args[1] = lucid_value_int(40);
    lucid_run_outcome outcome;
    lucid_task task;
    lucid_value result;
    CHECK(lucid_call(runtime, instance, lucid_str_from_cstr("add"), args, 2,
                     LUCID_FUEL_UNLIMITED, &outcome, &task, &result, &error) == LUCID_OK);
    CHECK(outcome == LUCID_RUN_DONE);
    CHECK(task.token == 0);
    CHECK(result.kind == LUCID_VALUE_INT && result.as.integer == 42);

    lucid_value name_arg = lucid_value_string(lucid_str_from_cstr("C"));
    CHECK(lucid_call(runtime, instance, lucid_str_from_cstr("smoke.greet"), &name_arg, 1,
                     10000, &outcome, &task, &result, &error) == LUCID_OK);
    CHECK(result.kind == LUCID_VALUE_STRING);
    CHECK(result.as.string.length == 7 &&
          memcmp(result.as.string.data, "hello C", 7) == 0);

    CHECK(lucid_call(runtime, instance, lucid_str_from_cstr("state_demo"), NULL, 0, 10000,
                     &outcome, &task, &result, &error) == LUCID_OK);
    CHECK(result.kind == LUCID_VALUE_INT && result.as.integer == 2);

    lucid_value state_value;
    CHECK(lucid_instance_get_state(runtime, instance, lucid_str_from_cstr("smoke.counter"),
                                   &state_value, &error) == LUCID_OK);
    CHECK(state_value.kind == LUCID_VALUE_INT && state_value.as.integer == 2);
    lucid_value new_counter = lucid_value_int(50);
    CHECK(lucid_instance_set_state(runtime, instance, lucid_str_from_cstr("smoke.counter"),
                                   &new_counter, &error) == LUCID_OK);
    CHECK(lucid_instance_get_state(runtime, instance, lucid_str_from_cstr("counter"),
                                   &state_value, &error) == LUCID_OK);
    CHECK(state_value.as.integer == 50);

    lucid_instance_info instance_info;
    CHECK(lucid_instance_get_info(runtime, instance, &instance_info, &error) == LUCID_OK);
    CHECK(instance_info.flags == 0 && instance_info.task_count == 0);

    /* Snapshot, encode, decode, restore. */
    lucid_snapshot snapshot;
    lucid_snapshot_info snapshot_info;
    CHECK(lucid_snapshot_take(runtime, instance, &snapshot, &snapshot_info, &error) ==
          LUCID_OK);
    CHECK(snapshot_info.flags == 0);
    CHECK(snapshot_info.field_count == 4 && snapshot_info.serialized_count == 4);
    uint32_t field_count = 0;
    CHECK(lucid_snapshot_field_count(runtime, snapshot, &field_count, &error) == LUCID_OK);
    CHECK(field_count == 4);
    lucid_data_value data_value;
    CHECK(lucid_snapshot_read_field_by_name(runtime, snapshot,
                                            lucid_str_from_cstr("smoke.counter"),
                                            &data_value, &error) == LUCID_OK);
    CHECK(data_value.kind == LUCID_DATA_INT && data_value.as.integer == 50);

    lucid_bytes encoded;
    memset(&encoded, 0, sizeof(encoded));
    CHECK(lucid_snapshot_encode(runtime, snapshot, &encoded, &error) == LUCID_OK);
    CHECK(encoded.length > 8 && memcmp(encoded.data, "LUXS", 4) == 0);
    lucid_snapshot decoded;
    CHECK(lucid_snapshot_decode(runtime, encoded.data, encoded.length, &decoded, &error) ==
          LUCID_OK);
    lucid_snapshot invalid_snapshot;
    CHECK(lucid_snapshot_decode(runtime, "bad", 3, &invalid_snapshot, &error) ==
          LUCID_ERR_SNAPSHOT_FORMAT);
    CHECK(invalid_snapshot.token == 0);

    lucid_instance restored;
    CHECK(lucid_instance_create(runtime, module, &limits, NULL, 0, &restored, &error) ==
          LUCID_OK);
    lucid_restore_report report;
    CHECK(lucid_instance_restore(runtime, restored, decoded, 0, &report, &error) == LUCID_OK);
    uint32_t report_count = 0;
    CHECK(lucid_restore_report_count(runtime, report, &report_count, &error) == LUCID_OK);
    CHECK(report_count == 4);
    uint32_t j;
    for (j = 0; j < report_count; ++j)
    {
        lucid_restore_entry entry;
        CHECK(lucid_restore_report_info(runtime, report, j, &entry, &error) == LUCID_OK);
        CHECK(entry.outcome == LUCID_RESTORE_RESTORED);
    }
    CHECK(lucid_instance_get_state(runtime, restored, lucid_str_from_cstr("smoke.counter"),
                                   &state_value, &error) == LUCID_OK);
    CHECK(state_value.as.integer == 50);

    lucid_runtime_stats stats;
    CHECK(lucid_runtime_get_stats(runtime, &stats, &error) == LUCID_OK);
    CHECK(stats.live_modules == 1);
    CHECK(stats.live_instances == 2);
    CHECK(stats.live_snapshots >= 2);
    CHECK(stats.live_reports == 1);
    CHECK(stats.live_buffers == 1); /* encoded still live */
    CHECK(stats.live_tasks == 0);

    lucid_bytes_release(runtime, &encoded);
    CHECK(lucid_restore_report_release(runtime, report, &error) == LUCID_OK);
    CHECK(lucid_snapshot_release(runtime, decoded, &error) == LUCID_OK);
    CHECK(lucid_snapshot_release(runtime, snapshot, &error) == LUCID_OK);
    CHECK(lucid_instance_destroy(runtime, restored, &error) == LUCID_OK);
    CHECK(lucid_instance_destroy(runtime, instance, &error) == LUCID_OK);
    CHECK(lucid_instance_destroy(runtime, instance, &error) == LUCID_ERR_BAD_HANDLE);
    CHECK(lucid_module_release(runtime, module, &error) == LUCID_OK);
    CHECK(lucid_runtime_get_stats(runtime, &stats, &error) == LUCID_OK);
    CHECK(stats.live_modules == 0 && stats.live_instances == 0 && stats.live_tasks == 0 &&
          stats.live_snapshots == 0 && stats.live_reports == 0 && stats.live_buffers == 0);
    CHECK(stats.module_bytes == 0 && stats.instance_bytes == 0 &&
          stats.snapshot_bytes == 0 && stats.buffer_bytes == 0);

    lucid_runtime_destroy(runtime);
    free(bytes);
    printf("c_api_smoke passed\n");
    return 0;
}
